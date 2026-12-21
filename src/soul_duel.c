/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file soul_duel.c
 *     Gloomlight mode: single combat between two enemy titans.
 * @par Purpose:
 *     When two enemy titans (level 10 creatures entered by a soul transfer) come close and see
 *     each other, they're locked into single combat:
 *     - Neither can leave the arena, a circle around the point where they met, nor can their
 *       Archons leave them.
 *     - Only they can hurt each other. Other creatures, traps and Keepers can't touch them,
 *       and they can't hurt other creatures.
 *     - It ends when one of them falls or its Archon is gone, or as a draw after soul_duel_time.
 *       After a draw both teams rest for soul_duel_rest before another single combat.
 * @par Comment:
 *     The state is in struct SoulTransfer of both teams. Everything here runs on the synced game
 *     path; what the players see and hear of it is in soul_transfer_gui.c.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "soul_duel.h"

#include "bflib_math.h"
#include "bflib_planar.h"
#include "config_rules.h"
#include "config_terrain.h"
#include "creature_control.h"
#include "creature_senses.h"
#include "creature_states.h"
#include "dungeon_data.h"
#include "engine_camera.h"
#include "game_legacy.h"
#include "map_blocks.h"
#include "map_columns.h"
#include "map_data.h"
#include "packets.h"
#include "player_data.h"
#include "player_utils.h"
#include "slab_data.h"
#include "soul_transfer.h"
#include "soul_transfer_gui.h"
#include "thing_creature.h"
#include "thing_data.h"
#include "thing_effects.h"
#include "thing_navigate.h"
#include "thing_physics.h"
#include "user_roles.h"
#include "post_inc.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
/** The ring of fire: each turn one of its flames is lit, and burns about as long as a full round takes. */
#define ARENA_FLAMES 36
/** Turns between two lightning strikes from titan to titan, and the spacing of their sparks. */
#define DUEL_LIGHTNING_TURNS 50
#define DUEL_LIGHTNING_SPACING 96
/** Turns the ground shakes: when a single combat starts or ends, and at each lightning strike. */
#define DUEL_QUAKE_TURNS 25
#define DUEL_LIGHTNING_QUAKE_TURNS 4

/** The titan of this team, or INVALID_THING. It may be dying. */
struct Thing *get_team_titan(PlayerNumber plyr_idx)
{
    const struct SoulTransfer *st = get_team_soul_transfer(plyr_idx);
    if ((st == NULL) || (st->vessel_kind != SoulVsl_Titan) || (st->vessel_idx == 0)) {
        return INVALID_THING;
    }
    struct Thing *thing = thing_get(st->vessel_idx);
    if (!thing_exists(thing) || !thing_is_creature(thing) || (thing->creation_turn != st->vessel_creation)) {
        return INVALID_THING;
    }
    return thing;
}

static TbBool titan_can_fight(const struct Thing *thing)
{
    return !thing_is_invalid(thing) && (thing->health >= 0) && !creature_is_dying(thing)
        && !creature_is_being_unconscious(thing) && !thing_is_picked_up(thing);
}

/** Whether this creature is locked into single combat. Called for many creatures each turn, so it's kept cheap. */
TbBool creature_in_soul_duel(const struct Thing *thing)
{
    if (thing_is_invalid(thing) || !thing_is_creature(thing) || is_neutral_thing(thing)) {
        return false;
    }
    const struct Dungeon *dungeon = get_dungeon(thing->owner);
    if (dungeon_invalid(dungeon)) {
        return false;
    }
    const struct SoulTransfer *st = &dungeon->soul_transfer;
    return (st->duel_rival != 0) && (st->vessel_idx == thing->index) && (st->vessel_creation == thing->creation_turn);
}

/** Whether single combat keeps the source from affecting the target: one of them is in it, but not against the other.
 * @param target The creature being attacked. Other things are never shielded.
 * @param source The attacker, or anything else, even INVALID_THING. */
TbBool soul_duel_shields(const struct Thing *target, const struct Thing *source)
{
    if (thing_is_invalid(target) || !thing_is_creature(target) || (target == source)) {
        return false;
    }
    const TbBool target_duels = creature_in_soul_duel(target);
    const TbBool source_duels = creature_in_soul_duel(source);
    if (!target_duels && !source_duels) {
        return false;
    }
    return !target_duels || !source_duels || (get_dungeon(target->owner)->soul_transfer.duel_rival != source->owner + 1);
}

/** An Archon can't leave its titan during single combat.
 * @return True if the packet's action must be dropped. */
TbBool soul_duel_blocks_packet(NetUserId user, const struct Packet *pckt)
{
    if (pckt->action != PckA_DirectCtrlExit) {
        return false;
    }
    if (!creature_in_soul_duel(thing_get(get_user_state(user)->controlled_thing_idx))) {
        return false;
    }
    soul_transfer_hint(user, "No escape!");
    return true;
}

static void shake_all_keepers(int turns)
{
    for (PlayerNumber i = 0; i < PLAYERS_COUNT; i++) {
        struct Dungeon *dungeon = get_dungeon(i);
        if (!dungeon_invalid(dungeon) && player_exists(get_player(i))) {
            dungeon->camera_deviate_quake = max(dungeon->camera_deviate_quake, turns);
        }
    }
}

static MapCoordDelta arena_radius(const struct ArchonRulesConfig *rules)
{
    // never so small that the titans already stand outside when it starts
    return (max(rules->soul_duel_arena, rules->soul_duel_range / 2 + 2)) * COORD_PER_STL;
}

static void set_duel_side(struct SoulTransfer *st, PlayerNumber rival, const struct Thing *thing, const struct Coord3d *center, GameTurn deadline)
{
    st->duel_rival = rival + 1;
    st->duel_deadline = deadline;
    st->duel_x = center->x.val;
    st->duel_y = center->y.val;
    st->duel_safe_x = thing->mappos.x.val;
    st->duel_safe_y = thing->mappos.y.val;
}

static struct Coord3d titan_chest(const struct Thing *thing)
{
    struct Coord3d pos = thing->mappos;
    pos.z.val += thing->clipbox_size_z / 2;
    return pos;
}

static void start_duel(PlayerNumber plyr1, PlayerNumber plyr2, const struct Thing *titan1, const struct Thing *titan2)
{
    // the rules of the lower player number count for both
    const struct ArchonRulesConfig *rules = &game.conf.rules[plyr1].archon;
    struct Coord3d center = titan1->mappos;
    center.x.val = (titan1->mappos.x.val + titan2->mappos.x.val) / 2;
    center.y.val = (titan1->mappos.y.val + titan2->mappos.y.val) / 2;
    const GameTurn deadline = get_gameturn() + rules->soul_duel_time;
    set_duel_side(get_team_soul_transfer(plyr1), plyr2, titan1, &center, deadline);
    set_duel_side(get_team_soul_transfer(plyr2), plyr1, titan2, &center, deadline);
    SYNCLOG("Single combat of players %d and %d: things %d and %d", (int)plyr1, (int)plyr2, (int)titan1->index, (int)titan2->index);
    create_effect(&titan1->mappos, TngEff_SpangleRedBig, titan1->owner);
    create_effect(&titan2->mappos, TngEff_SpangleRedBig, titan2->owner);
    shake_all_keepers(DUEL_QUAKE_TURNS);
    soul_duel_announce_start();
}

static void end_duel_side(struct SoulTransfer *st, GameTurn rest_until)
{
    st->duel_rival = 0;
    st->duel_deadline = 0;
    st->duel_rest_until = rest_until;
}

/** Ends a single combat. Without a winner (-1) it's a draw if both still stand, or both have fallen. */
static void end_duel(PlayerNumber plyr1, PlayerNumber plyr2, PlayerNumber winner)
{
    struct SoulTransfer *st1 = get_team_soul_transfer(plyr1);
    struct SoulTransfer *st2 = get_team_soul_transfer(plyr2);
    SYNCLOG("Single combat of players %d and %d ends, winner %d", (int)plyr1, (int)plyr2, (int)winner);
    if (winner >= 0) {
        const struct SoulTransfer *loser = (winner == plyr1) ? st2 : st1;
        struct Coord3d pos;
        pos.x.val = loser->duel_safe_x;
        pos.y.val = loser->duel_safe_y;
        pos.z.val = get_floor_height_at(&pos);
        create_effect(&pos, TngEff_Explosion5, winner);
        create_effect(&pos, TngEff_Eruption, winner);
        shake_all_keepers(DUEL_QUAKE_TURNS);
    }
    const GameTurn rest_until = get_gameturn() + game.conf.rules[plyr1].archon.soul_duel_rest;
    end_duel_side(st1, rest_until);
    end_duel_side(st2, rest_until);
    soul_duel_announce_end(winner);
}

/** Puts a titan that left the arena back where it last stood inside it. */
static void keep_in_arena(struct SoulTransfer *st, struct Thing *thing, MapCoordDelta radius)
{
    struct Coord3d center = thing->mappos;
    center.x.val = st->duel_x;
    center.y.val = st->duel_y;
    if (get_2d_distance(&center, &thing->mappos) <= radius) {
        st->duel_safe_x = thing->mappos.x.val;
        st->duel_safe_y = thing->mappos.y.val;
        return;
    }
    struct Coord3d pos = thing->mappos;
    pos.x.val = st->duel_safe_x;
    pos.y.val = st->duel_safe_y;
    pos.z.val = max((MapCoord)thing->mappos.z.val, (MapCoord)get_floor_height_under_thing_at(thing, &pos));
    move_thing_in_map(thing, &pos);
}

static void draw_arena(const struct SoulTransfer *st, PlayerNumber owner, MapCoordDelta radius)
{
    const long angle = (long)(get_gameturn() % ARENA_FLAMES) * DEGREES_360 / ARENA_FLAMES;
    struct Coord3d pos;
    pos.x.val = clamp(st->duel_x + distance_with_angle_to_coord_x(radius, angle), 0, (game.map_subtiles_x + 1) * COORD_PER_STL - 1);
    pos.y.val = clamp(st->duel_y + distance_with_angle_to_coord_y(radius, angle), 0, (game.map_subtiles_y + 1) * COORD_PER_STL - 1);
    const struct SlabConfigStats *slabst = get_slab_stats(get_slabmap_for_subtile(pos.x.stl.num, pos.y.stl.num));
    if (flag_is_set(slabst->block_flags, SlbAtFlg_Blocking)) {
        return; // inside a wall
    }
    pos.z.val = get_floor_height_at(&pos);
    create_effect_element(&pos, TngEffElm_LavaFlameStationary, owner);
}

static void process_duel(PlayerNumber plyr1, PlayerNumber plyr2)
{
    struct SoulTransfer *st1 = get_team_soul_transfer(plyr1);
    struct SoulTransfer *st2 = get_team_soul_transfer(plyr2);
    struct Thing *titan1 = get_team_titan(plyr1);
    struct Thing *titan2 = get_team_titan(plyr2);
    const TbBool stands1 = titan_can_fight(titan1);
    const TbBool stands2 = titan_can_fight(titan2);
    if (!stands1 || !stands2) {
        end_duel(plyr1, plyr2, stands1 ? plyr1 : stands2 ? plyr2 : -1);
        return;
    }
    if (get_gameturn() >= st1->duel_deadline) {
        end_duel(plyr1, plyr2, -1);
        return;
    }
    const MapCoordDelta radius = arena_radius(&game.conf.rules[plyr1].archon);
    keep_in_arena(st1, titan1, radius);
    keep_in_arena(st2, titan2, radius);
    draw_arena(st1, plyr1, radius);
    if ((get_gameturn() % DUEL_LIGHTNING_TURNS) == 0) {
        const struct Coord3d pos1 = titan_chest(titan1);
        const struct Coord3d pos2 = titan_chest(titan2);
        draw_lightning(&pos1, &pos2, DUEL_LIGHTNING_SPACING, TngEffElm_ElectricBall3);
        shake_all_keepers(DUEL_LIGHTNING_QUAKE_TURNS);
    }
}

static TbBool titans_meet(PlayerNumber plyr1, PlayerNumber plyr2)
{
    if (!players_are_enemies(plyr1, plyr2)) {
        return false;
    }
    const struct Thing *titan1 = get_team_titan(plyr1);
    const struct Thing *titan2 = get_team_titan(plyr2);
    if (!titan_can_fight(titan1) || !titan_can_fight(titan2)) {
        return false;
    }
    if ((get_gameturn() < get_team_soul_transfer(plyr1)->duel_rest_until) || (get_gameturn() < get_team_soul_transfer(plyr2)->duel_rest_until)) {
        return false;
    }
    if (get_2d_distance(&titan1->mappos, &titan2->mappos) > game.conf.rules[plyr1].archon.soul_duel_range * COORD_PER_STL) {
        return false;
    }
    const struct Coord3d pos1 = titan_chest(titan1);
    const struct Coord3d pos2 = titan_chest(titan2);
    return line_of_sight_3d(&pos1, &pos2);
}

/** Runs one game turn of all single combats, and starts new ones. Call after process_soul_transfer() of all teams. */
void process_soul_duels(void)
{
    TbBool any_duel = false;
    for (PlayerNumber plyr1 = 0; plyr1 < PLAYERS_COUNT; plyr1++)
    {
        const struct SoulTransfer *st1 = get_team_soul_transfer(plyr1);
        if (st1 == NULL) {
            continue;
        }
        if (st1->duel_rival != 0) {
            // each pair is processed once, from its lower player number
            const PlayerNumber rival = st1->duel_rival - 1;
            if (rival > plyr1) {
                process_duel(plyr1, rival);
            }
        } else if (st1->vessel_kind == SoulVsl_Titan) {
            for (PlayerNumber plyr2 = plyr1 + 1; plyr2 < PLAYERS_COUNT; plyr2++) {
                const struct SoulTransfer *st2 = get_team_soul_transfer(plyr2);
                if ((st2 != NULL) && (st2->duel_rival == 0) && titans_meet(plyr1, plyr2)) {
                    start_duel(plyr1, plyr2, get_team_titan(plyr1), get_team_titan(plyr2));
                    break;
                }
            }
        }
        any_duel |= (st1->duel_rival != 0);
    }
    soul_duel_update_music(any_duel);
}

/******************************************************************************/
#ifdef __cplusplus
}
#endif
