/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file soul_transfer.c
 *     Gloomlight mode: soul transfer, how an Archon possesses a creature of its team.
 * @par Purpose:
 *     Runs the per-team cycle
 *       Cooldown -> Ready -> (Archon picks target + sacrifice) -> AwaitKeeper -> Possessing -> Cooldown.
 *     - The sacrifice must be another creature of the same type as the target
 *       (and worth at least soul_transfer_sacrifice_worth percent of it).
 *     - The Keeper pays gold for the target, more the more it's worth (soul_transfer_cost()).
 *     - The Keeper approves or refuses within soul_transfer_decision_time game turns.
 *       Approve: the gold is paid, the Archon enters the target and the sacrifice dies.
 *       Refuse: the request is dropped and the Archon may pick again.
 *       No answer: both creatures die and the cooldown starts.
 *       Without enough gold, approving or not answering kills the target only, and the cooldown starts.
 *     - If either creature becomes unavailable while waiting (dies, leaves, is picked up...),
 *       the request is cancelled and nobody dies.
 *     - The cooldown (soul_transfer_cooldown game turns) starts when a possession ends.
 *     - The Archon may possess the team's diggers (imps) freely, except while a request waits for
 *       the Keeper: no sacrifice, no approval, and a running cooldown keeps running.
 *     - Soul harvest: each enemy it defeats inside a digger shortens a running cooldown.
 *     The creature an Archon is inside (its vessel) is enlarged; a digger is also faster and
 *     stronger in melee. Both last until the Archon leaves it.
 *     - A level 10 creature entered by a soul transfer is a titan: gigantic, slow, and announced to
 *       all players. Two enemy titans that meet are locked into single combat, see soul_duel.c.
 * @par Comment:
 *     Everything here runs on the synced game path: the Archon's picks arrive as its possess
 *     clicks or, from its chooser window, as PckA_SoulTransferRequest; the Keeper's answer as
 *     PckA_SoulTransferAnswer.
 *     Team messages are synced game messages, so their text must not depend on the client
 *     (no translated names). Personal hints and effects are local, see soul_transfer_gui.c.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "soul_transfer.h"

#include "config_creature.h"
#include "config_magic.h"
#include "config_rules.h"
#include "creature_control.h"
#include "creature_states.h"
#include "dungeon_data.h"
#include "game_legacy.h"
#include "gui_msgs.h"
#include "magic_powers.h"
#include "net_game.h"
#include "packets.h"
#include "player_data.h"
#include "player_instances.h"
#include "player_utils.h"
#include "power_hand.h"
#include "soul_transfer_gui.h"
#include "thing_creature.h"
#include "thing_data.h"
#include "thing_effects.h"
#include "thing_stats.h"
#include "user_roles.h"
#include "post_inc.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
/** The Archon hears the alarm bell this many seconds before its cooldown ends. */
#define SOUL_TRANSFER_ALARM_SECONDS 5

struct SoulTransfer *get_team_soul_transfer(PlayerNumber plyr_idx)
{
    struct Dungeon *dungeon = get_players_num_dungeon(plyr_idx);
    if (dungeon_invalid(dungeon)) {
        return NULL;
    }
    return &dungeon->soul_transfer;
}

/** A creature that may take part in a soul transfer for this team right now, or INVALID_THING. */
static struct Thing *available_creature(ThingIndex idx, GameTurn creation, PlayerNumber plyr_idx)
{
    if (idx == 0) {
        return INVALID_THING;
    }
    struct Thing *thing = thing_get(idx);
    if (!thing_exists(thing) || !thing_is_creature(thing) || (thing->creation_turn != creation) || (thing->owner != plyr_idx)) {
        return INVALID_THING;
    }
    if (creature_is_dying(thing) || creature_is_being_unconscious(thing) || creature_is_leaving_and_cannot_be_stopped(thing)
     || creature_is_kept_in_custody(thing) || thing_is_picked_up(thing)) {
        return INVALID_THING;
    }
    if (get_user_controlling_thing(thing, UCT_Direct | UCT_Passenger | UCT_PossessionEntryZoom) >= 0) {
        return INVALID_THING;
    }
    return thing;
}

/** Whether this creature can be the target of a soul transfer right now. Diggers can't: they're possessed for free. */
TbBool soul_transfer_can_be_vessel(const struct Thing *thing, PlayerNumber plyr_idx)
{
    return !thing_is_invalid(available_creature(thing->index, thing->creation_turn, plyr_idx))
        && !thing_is_creature_special_digger(thing)
        && !flag_is_set(get_creature_model_flags(thing), CMF_CannotPossess);
}

/** Whether this creature is available to be sacrificed right now, for some target. */
TbBool soul_transfer_can_be_sacrificed(const struct Thing *thing, PlayerNumber plyr_idx)
{
    return !thing_is_invalid(available_creature(thing->index, thing->creation_turn, plyr_idx))
        && !thing_is_creature_special_digger(thing);
}

/** Whether a creature is the right sacrifice for this target: another one of its type, worth enough. */
TbBool soul_transfer_sacrifice_matches(const struct Thing *target, const struct Thing *sacrifice)
{
    if ((sacrifice->index == target->index) || (sacrifice->model != target->model)) {
        return false;
    }
    const long min_percent = game.conf.rules[target->owner].archon.soul_transfer_sacrifice_worth;
    return get_creature_thing_score(sacrifice) * 100 >= get_creature_thing_score(target) * min_percent;
}

/** Gold the Keeper pays to have the Archon enter this creature. */
GoldAmount soul_transfer_cost(const struct Thing *target)
{
    const struct ArchonRulesConfig *rules = &game.conf.rules[target->owner].archon;
    const struct CreatureControl *cctrl = creature_control_get_from_thing(target);
    const int64_t base = (int64_t)get_creature_thing_score(target) * rules->soul_transfer_gold_per_worth;
    const int64_t cost = base * (100 + (int64_t)rules->soul_transfer_gold_per_level * cctrl->exp_level) / 100;
    return (GoldAmount)min(cost, (int64_t)INT32_MAX);
}

TbBool soul_transfer_affordable(const struct Thing *target)
{
    const struct Dungeon *dungeon = get_players_num_dungeon(target->owner);
    return !dungeon_invalid(dungeon) && (dungeon->total_money_owned >= soul_transfer_cost(target));
}

static void clear_pair(struct SoulTransfer *st)
{
    st->target_idx = 0;
    st->target_creation = 0;
    st->sacrifice_idx = 0;
    st->sacrifice_creation = 0;
}

static void enter_ready(struct SoulTransfer *st)
{
    st->phase = SoulTr_Ready;
    st->phase_deadline = 0;
    clear_pair(st);
}

static void enter_cooldown(PlayerNumber plyr_idx, struct SoulTransfer *st)
{
    st->phase = SoulTr_Cooldown;
    st->phase_deadline = get_gameturn() + game.conf.rules[plyr_idx].archon.soul_transfer_cooldown;
    clear_pair(st);
}

/** A synced message for the team only, with the Possess icon.
 * TODO: translated GUI strings; they must still be identical on every client. */
static void team_message(PlayerNumber plyr_idx, const char *text)
{
    targeted_message_add(MsgType_KeeperSpell, PwrK_POSSESS, plyr_idx, GUI_MESSAGES_DELAY, "%s", text);
}

/******************************************************************************/

/** How an Archon inhabits this creature, or SoulVsl_None. */
enum SoulVesselKind get_soul_vessel_kind(const struct Thing *thing)
{
    if (is_neutral_thing(thing)) {
        return SoulVsl_None;
    }
    // get_dungeon(), because creature stats are also computed while a map loads
    const struct Dungeon *dungeon = get_dungeon(thing->owner);
    if (dungeon_invalid(dungeon)) {
        return SoulVsl_None;
    }
    const struct SoulTransfer *st = &dungeon->soul_transfer;
    if ((st->vessel_idx == 0) || (st->vessel_idx != thing->index) || (st->vessel_creation != thing->creation_turn)) {
        return SoulVsl_None;
    }
    return (enum SoulVesselKind)st->vessel_kind;
}

long soul_vessel_modify_size(const struct Thing *thing, long size)
{
    const enum SoulVesselKind kind = get_soul_vessel_kind(thing);
    if (kind == SoulVsl_None) {
        return size;
    }
    if (kind == SoulVsl_Titan) {
        return size * game.conf.rules[thing->owner].archon.soul_transfer_titan_size / 100;
    }
    return size * game.conf.rules[thing->owner].archon.soul_transfer_vessel_size / 100;
}

long soul_vessel_modify_speed(const struct Thing *thing, long speed)
{
    const enum SoulVesselKind kind = get_soul_vessel_kind(thing);
    if (kind == SoulVsl_Titan) {
        return max(1L, speed * game.conf.rules[thing->owner].archon.soul_transfer_titan_speed / 100);
    }
    if (kind != SoulVsl_Imp) {
        return speed;
    }
    return speed * game.conf.rules[thing->owner].archon.soul_transfer_imp_speed / 100;
}

long soul_vessel_modify_strength(const struct Thing *thing, long strength)
{
    if (get_soul_vessel_kind(thing) != SoulVsl_Imp) {
        return strength;
    }
    return strength * game.conf.rules[thing->owner].archon.soul_transfer_imp_strength / 100;
}

/** Size and speed are stored on the creature, so they're recomputed when it becomes or stops being a vessel. */
static void refresh_vessel_stats(ThingIndex idx, GameTurn creation)
{
    if (idx == 0) {
        return;
    }
    struct Thing *thing = thing_get(idx);
    if (!thing_exists(thing) || !thing_is_creature(thing) || (thing->creation_turn != creation)) {
        return;
    }
    struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
    set_creature_size_stuff(thing);
    cctrl->max_speed = calculate_correct_creature_maxspeed(thing);
}

/** Tracks which creature the Archon is inside. Without an Archon (archon < 0) there is no vessel. */
static void update_vessel(PlayerNumber plyr_idx, struct SoulTransfer *st, NetUserId archon)
{
    ThingIndex idx = 0;
    GameTurn creation = 0;
    if (archon >= 0) {
        const ThingIndex controlled_idx = get_user_state(archon)->controlled_thing_idx;
        const struct Thing *thing = thing_get(controlled_idx);
        if ((controlled_idx != 0) && thing_exists(thing) && thing_is_creature(thing) && (thing->owner == plyr_idx)) {
            idx = thing->index;
            creation = thing->creation_turn;
        }
    }
    if ((idx == st->vessel_idx) && (creation == st->vessel_creation)) {
        return;
    }
    const ThingIndex old_idx = st->vessel_idx;
    const GameTurn old_creation = st->vessel_creation;
    st->vessel_idx = idx;
    st->vessel_creation = creation;
    if (idx == 0) {
        st->vessel_kind = SoulVsl_None;
    } else if (st->phase != SoulTr_Possessing) {
        st->vessel_kind = SoulVsl_Imp;
    } else if (creature_control_get_from_thing(thing_get(idx))->exp_level >= CREATURE_MAX_LEVEL - 1) {
        st->vessel_kind = SoulVsl_Titan;
        soul_titan_announce(plyr_idx);
    } else {
        st->vessel_kind = SoulVsl_Transfer;
    }
    refresh_vessel_stats(old_idx, old_creation);
    refresh_vessel_stats(idx, creation);
}

/** The Archon clicked a digger: it enters at once, dropping a half-made pick. */
static void possess_digger(NetUserId user, PlayerNumber plyr_idx, struct SoulTransfer *st, struct Thing *thing)
{
    if (magic_use_available_power_on_thing(plyr_idx, user, PwrK_POSSESS, 0, thing->mappos.x.stl.num, thing->mappos.y.stl.num,
        thing, PwMod_CastForFree) != Lb_SUCCESS) {
        soul_transfer_hint(user, "Cannot be possessed");
        return;
    }
    clear_pair(st);
}

/** Soul harvest: an enemy defeated (killed or knocked out) by an Archon's digger shortens the running cooldown. */
void soul_transfer_harvest(const struct Thing *killer, const struct Thing *victim)
{
    if (!thing_exists(killer) || (get_soul_vessel_kind(killer) != SoulVsl_Imp) || !players_are_enemies(killer->owner, victim->owner)) {
        return;
    }
    struct SoulTransfer *st = &get_dungeon(killer->owner)->soul_transfer;
    const GameTurn now = get_gameturn();
    if ((st->phase != SoulTr_Cooldown) || (st->phase_deadline <= now)) {
        return;
    }
    const GameTurnDelta before = st->phase_deadline - now;
    const GameTurnDelta after = max(0, before - game.conf.rules[killer->owner].archon.soul_transfer_harvest);
    st->phase_deadline = now + after;
    // Local feedback only. The alarm normally rings on one exact turn, which this may have skipped.
    const NetUserId archon = seat_user_with_role(killer->owner, UsrRole_Archon);
    const GameTurnDelta alarm = SOUL_TRANSFER_ALARM_SECONDS * turns_per_second;
    if ((archon >= 0) && (before > alarm) && (after < alarm)) {
        soul_transfer_cooldown_alarm(archon);
    }
    soul_transfer_hint(archon, "Soul harvested!");
}

/** The Keeper approved or let the time run out without the gold to pay: only the target dies. */
static void forfeit_vessel(PlayerNumber plyr_idx, struct SoulTransfer *st, struct Thing *target)
{
    SYNCLOG("Soul transfer of player %d can't be paid (%d gold); thing %d dies",
        (int)plyr_idx, (int)soul_transfer_cost(target), (int)target->index);
    kill_creature(target, INVALID_THING, -1, CrDed_NoUnconscious | CrDed_NoRebirth);
    enter_cooldown(plyr_idx, st);
    team_message(plyr_idx, "Not enough gold for the soul transfer. The vessel perished.");
}

/** Runs one game turn of the soul transfer cycle of a team. Teams without an Archon are left alone. */
void process_soul_transfer(PlayerNumber plyr_idx)
{
    struct SoulTransfer *st = get_team_soul_transfer(plyr_idx);
    if (st == NULL) {
        return;
    }
    NetUserId archon = seat_user_with_role(plyr_idx, UsrRole_Archon);
    update_vessel(plyr_idx, st, archon);
    if (archon < 0) {
        return;
    }
    switch (st->phase)
    {
    case SoulTr_Cooldown:
        if (get_gameturn() >= st->phase_deadline) {
            enter_ready(st);
        } else if ((GameTurnDelta)(st->phase_deadline - get_gameturn()) == SOUL_TRANSFER_ALARM_SECONDS * turns_per_second) {
            // local sound only; turns_per_second may differ between clients, that's fine for a sound
            soul_transfer_cooldown_alarm(archon);
        }
        break;
    case SoulTr_Ready:
        if ((st->target_idx != 0) && thing_is_invalid(available_creature(st->target_idx, st->target_creation, plyr_idx))) {
            clear_pair(st);
            soul_transfer_hint(archon, "Vessel lost");
        }
        break;
    case SoulTr_AwaitKeeper:
    {
        NetUserId keeper = seat_user_with_role(plyr_idx, UsrRole_Keeper);
        struct Thing *target = available_creature(st->target_idx, st->target_creation, plyr_idx);
        struct Thing *sacrifice = available_creature(st->sacrifice_idx, st->sacrifice_creation, plyr_idx);
        if ((keeper < 0) || thing_is_invalid(target) || thing_is_invalid(sacrifice)) {
            // kill switch: nobody dies, the Archon may pick again
            enter_ready(st);
            team_message(plyr_idx, "Soul transfer cancelled: a creature is no longer available.");
            break;
        }
        if (get_gameturn() >= st->phase_deadline) {
            if (!soul_transfer_affordable(target)) {
                forfeit_vessel(plyr_idx, st, target);
                break;
            }
            SYNCLOG("Soul transfer of player %d timed out; both creatures die", (int)plyr_idx);
            kill_creature(target, INVALID_THING, -1, CrDed_NoUnconscious | CrDed_NoRebirth);
            kill_creature(sacrifice, INVALID_THING, -1, CrDed_NoUnconscious | CrDed_NoRebirth);
            enter_cooldown(plyr_idx, st);
            team_message(plyr_idx, "The Keeper did not answer. Both creatures perished.");
        }
        break;
    }
    case SoulTr_Possessing:
    {
        const struct UserState *ustate = get_user_state(archon);
        if ((ustate->controlled_thing_idx == 0) && (ustate->instance_num != PI_DirctCtrl)) {
            enter_cooldown(plyr_idx, st);
        }
        break;
    }
    default:
        enter_ready(st);
        break;
    }
}

/** An Archon's possess click is a soul transfer pick instead, and its chooser window sends a whole pair.
 * @return True if the packet was taken as a pick, so the caller drops its action.
 */
TbBool soul_transfer_take_archon_pick(NetUserId user, const struct Packet *pckt)
{
    if (!user_has_archon_role(user)) {
        return false;
    }
    if (pckt->action == PckA_SoulTransferRequest) {
        soul_transfer_archon_request(user, thing_get(pckt->actn_par1), thing_get(pckt->actn_par2));
        return true;
    }
    if ((pckt->action != PckA_UsePwrOnThing) || (pckt->actn_par1 != PwrK_POSSESS)) {
        return false;
    }
    soul_transfer_archon_pick(user, thing_get(pckt->actn_par2));
    return true;
}

/** Sends a checked pair to the Keeper. */
static void start_request(PlayerNumber plyr_idx, struct SoulTransfer *st, const struct Thing *target, const struct Thing *sacrifice)
{
    st->target_idx = target->index;
    st->target_creation = target->creation_turn;
    st->sacrifice_idx = sacrifice->index;
    st->sacrifice_creation = sacrifice->creation_turn;
    st->phase = SoulTr_AwaitKeeper;
    st->phase_deadline = get_gameturn() + game.conf.rules[plyr_idx].archon.soul_transfer_decision_time;
    SYNCLOG("Soul transfer of player %d requested: thing %d for sacrifice %d and %d gold",
        (int)plyr_idx, (int)st->target_idx, (int)st->sacrifice_idx, (int)soul_transfer_cost(target));
    team_message(plyr_idx, "The Archon requests a soul transfer.");
}

/** The Archon chose a vessel and a sacrifice in its chooser window. */
void soul_transfer_archon_request(NetUserId user, struct Thing *target, struct Thing *sacrifice)
{
    if (!user_has_archon_role(user)) {
        return;
    }
    const struct UserState *ustate = get_user_state(user);
    const PlayerNumber plyr_idx = ustate->player_id;
    struct SoulTransfer *st = get_team_soul_transfer(plyr_idx);
    if ((st == NULL) || (st->phase != SoulTr_Ready)) {
        return;
    }
    if ((ustate->controlled_thing_idx != 0) || (ustate->instance_num == PI_DirctCtrl)) {
        return; // already inside a creature, or entering one
    }
    if (seat_user_with_role(plyr_idx, UsrRole_Keeper) < 0) {
        soul_transfer_hint(user, "No Keeper to approve");
        return;
    }
    // the creatures may have changed since the Archon's click
    if (!thing_exists(target) || !soul_transfer_can_be_vessel(target, plyr_idx)) {
        soul_transfer_hint(user, "Vessel lost");
        return;
    }
    if (!thing_exists(sacrifice) || !soul_transfer_can_be_sacrificed(sacrifice, plyr_idx)
     || !soul_transfer_sacrifice_matches(target, sacrifice)) {
        soul_transfer_hint(user, "Sacrifice lost");
        return;
    }
    start_request(plyr_idx, st, target, sacrifice);
}

/** The Archon clicked a creature: first click picks the vessel, second the sacrifice (which sends the request). */
void soul_transfer_archon_pick(NetUserId user, struct Thing *thing)
{
    if (!user_has_archon_role(user)) {
        return;
    }
    const PlayerNumber plyr_idx = get_user_state(user)->player_id;
    struct SoulTransfer *st = get_team_soul_transfer(plyr_idx);
    if (st == NULL) {
        return;
    }
    const struct UserState *ustate = get_user_state(user);
    if ((ustate->controlled_thing_idx != 0) || (ustate->instance_num == PI_DirctCtrl)) {
        return; // already inside a creature, or entering one
    }
    if ((st->phase != SoulTr_Cooldown) && (st->phase != SoulTr_Ready)) {
        // the HUD already shows the pending request
        return;
    }
    if (thing_is_invalid(thing) || thing_is_invalid(available_creature(thing->index, thing->creation_turn, plyr_idx))) {
        soul_transfer_hint(user, "Pick a free creature of yours");
        return;
    }
    if (thing_is_creature_special_digger(thing)) {
        possess_digger(user, plyr_idx, st, thing);
        return;
    }
    if (st->phase == SoulTr_Cooldown) {
        soul_transfer_hint(user, "Only imps for now");
        return;
    }
    if (seat_user_with_role(plyr_idx, UsrRole_Keeper) < 0) {
        soul_transfer_hint(user, "No Keeper to approve");
        return;
    }
    if (st->target_idx == 0) {
        if (flag_is_set(get_creature_model_flags(thing), CMF_CannotPossess)) {
            soul_transfer_hint(user, "Cannot be possessed");
            return;
        }
        st->target_idx = thing->index;
        st->target_creation = thing->creation_turn;
        return;
    }
    if (thing->index == st->target_idx) {
        clear_pair(st);
        return;
    }
    struct Thing *target = available_creature(st->target_idx, st->target_creation, plyr_idx);
    if (thing_is_invalid(target)) {
        clear_pair(st);
        soul_transfer_hint(user, "Vessel lost");
        return;
    }
    if (!soul_transfer_sacrifice_matches(target, thing)) {
        soul_transfer_hint(user, "%s", (thing->model != target->model) ? "Must be the same type" : "Too weak a sacrifice");
        return;
    }
    start_request(plyr_idx, st, target, thing);
}

/** The Keeper answered the pending request. */
void soul_transfer_keeper_answer(NetUserId user, TbBool approve)
{
    const struct UserState *ustate = get_user_state(user);
    if (user_state_invalid(ustate) || (ustate->role != UsrRole_Keeper)) {
        return;
    }
    const PlayerNumber plyr_idx = ustate->player_id;
    struct SoulTransfer *st = get_team_soul_transfer(plyr_idx);
    if ((st == NULL) || (st->phase != SoulTr_AwaitKeeper)) {
        return;
    }
    NetUserId archon = seat_user_with_role(plyr_idx, UsrRole_Archon);
    struct Thing *target = available_creature(st->target_idx, st->target_creation, plyr_idx);
    struct Thing *sacrifice = available_creature(st->sacrifice_idx, st->sacrifice_creation, plyr_idx);
    if ((archon < 0) || thing_is_invalid(target) || thing_is_invalid(sacrifice)) {
        enter_ready(st);
        team_message(plyr_idx, "Soul transfer cancelled: a creature is no longer available.");
        return;
    }
    if (!approve) {
        enter_ready(st);
        team_message(plyr_idx, "The Keeper refused. The Archon's soul is smacked back.");
        soul_transfer_smack_back(archon);
        return;
    }
    if (!soul_transfer_affordable(target)) {
        forfeit_vessel(plyr_idx, st, target);
        return;
    }
    const GoldAmount cost = soul_transfer_cost(target);
    // Possess first, so nothing is paid and nothing dies if possession fails
    if (magic_use_available_power_on_thing(plyr_idx, archon, PwrK_POSSESS, 0, target->mappos.x.stl.num, target->mappos.y.stl.num,
        target, PwMod_CastForFree) != Lb_SUCCESS) {
        enter_ready(st);
        team_message(plyr_idx, "The soul transfer failed.");
        return;
    }
    SYNCLOG("Soul transfer of player %d approved: user %d enters thing %d for %d gold, thing %d is sacrificed",
        (int)plyr_idx, (int)archon, (int)target->index, (int)cost, (int)sacrifice->index);
    if (cost > 0) {
        if (take_money_from_dungeon(plyr_idx, cost, 1) < 0) {
            ERRORLOG("Player %d has the gold for a soul transfer, but it couldn't be taken", (int)plyr_idx);
        }
        create_price_effect(&sacrifice->mappos, plyr_idx, cost);
    }
    kill_creature(sacrifice, INVALID_THING, -1, CrDed_NoUnconscious | CrDed_NoRebirth);
    st->phase = SoulTr_Possessing;
    st->phase_deadline = 0;
    clear_pair(st);
    team_message(plyr_idx, "The sacrifice is made. The Archon's soul enters its vessel.");
}

/** For local input: whether the local user is a Keeper with a request to answer. */
TbBool soul_transfer_awaits_local_keeper(void)
{
    const NetUserId user = get_local_user();
    const struct UserState *ustate = get_user_state(user);
    if (user_state_invalid(ustate) || (ustate->role != UsrRole_Keeper) || (ustate->player_id == PLAYER_NONE)) {
        return false;
    }
    const struct SoulTransfer *st = get_team_soul_transfer(ustate->player_id);
    return (st != NULL) && (st->phase == SoulTr_AwaitKeeper);
}

/******************************************************************************/
#ifdef __cplusplus
}
#endif
