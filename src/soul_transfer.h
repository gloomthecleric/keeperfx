/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file soul_transfer.h
 *     Header file for soul_transfer.c.
 * @par Purpose:
 *     Gloomlight mode: soul transfer, how an Archon possesses a creature of its team.
 * @par Comment:
 *     The Archon picks a creature to inhabit and another of the same type to sacrifice.
 *     The Keeper has a few seconds to approve, which costs gold, or refuse; if it doesn't
 *     answer, both creatures die. If it can't pay, only the creature to inhabit dies.
 *     After a possession ends there is a cooldown.
 */
/******************************************************************************/
#ifndef DK_SOUL_TRANSFER_H
#define DK_SOUL_TRANSFER_H

#include "bflib_basics.h"
#include "globals.h"
#include "net_main.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
struct Packet;
struct Thing;

enum SoulTransferPhase {
    SoulTr_Cooldown = 0, /**< Waiting for phase_deadline. A zeroed dungeon starts here and becomes Ready at once. */
    SoulTr_Ready,        /**< The Archon may pick a target, then a sacrifice. */
    SoulTr_AwaitKeeper,  /**< A request waits for the Keeper until phase_deadline. */
    SoulTr_Possessing,   /**< The Archon is inside the target. */
};

/** How an Archon inhabits its current creature. */
enum SoulVesselKind {
    SoulVsl_None = 0,
    SoulVsl_Transfer, /**< Entered by a soul transfer: huge. */
    SoulVsl_Imp,      /**< A digger, always possessed for free: huge, faster and stronger in melee. */
    SoulVsl_Titan,    /**< A level 10 creature entered by a soul transfer: gigantic and slow, see soul_duel.c. */
};

#pragma pack(1)
/** Soul transfer state of one dungeon (one team). Synced and saved, part of struct Dungeon. */
struct SoulTransfer {
    unsigned char phase; /**< enum SoulTransferPhase */
    GameTurn phase_deadline;
    ThingIndex target_idx;
    GameTurn target_creation;
    ThingIndex sacrifice_idx;
    GameTurn sacrifice_creation;
    ThingIndex vessel_idx; /**< The creature the Archon is inside right now, or 0. */
    GameTurn vessel_creation;
    unsigned char vessel_kind; /**< enum SoulVesselKind */
    unsigned char duel_rival; /**< Single combat: player number of the other team plus 1, or 0 for none. */
    GameTurn duel_deadline;   /**< When it ends as a draw. */
    GameTurn duel_rest_until; /**< No new single combat before this turn. */
    int32_t duel_x; /**< Center of the arena. */
    int32_t duel_y;
    int32_t duel_safe_x; /**< Where this team's titan last stood inside the arena. */
    int32_t duel_safe_y;
};
#pragma pack()

/******************************************************************************/
struct SoulTransfer *get_team_soul_transfer(PlayerNumber plyr_idx);
void process_soul_transfer(PlayerNumber plyr_idx);
TbBool soul_transfer_take_archon_pick(NetUserId user, const struct Packet *pckt);
void soul_transfer_archon_pick(NetUserId user, struct Thing *thing);
void soul_transfer_archon_request(NetUserId user, struct Thing *target, struct Thing *sacrifice);
void soul_transfer_keeper_answer(NetUserId user, TbBool approve);
TbBool soul_transfer_awaits_local_keeper(void);
TbBool soul_transfer_can_be_vessel(const struct Thing *thing, PlayerNumber plyr_idx);
TbBool soul_transfer_can_be_sacrificed(const struct Thing *thing, PlayerNumber plyr_idx);
TbBool soul_transfer_sacrifice_matches(const struct Thing *target, const struct Thing *sacrifice);
GoldAmount soul_transfer_cost(const struct Thing *target);
TbBool soul_transfer_affordable(const struct Thing *target);
void soul_transfer_harvest(const struct Thing *killer, const struct Thing *victim);
enum SoulVesselKind get_soul_vessel_kind(const struct Thing *thing);
long soul_vessel_modify_size(const struct Thing *thing, long size);
long soul_vessel_modify_speed(const struct Thing *thing, long speed);
long soul_vessel_modify_strength(const struct Thing *thing, long strength);
/******************************************************************************/
#ifdef __cplusplus
}
#endif
#endif
