/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file soul_duel.h
 *     Header file for soul_duel.c.
 * @par Purpose:
 *     Gloomlight mode: single combat between two enemy titans.
 * @par Comment:
 *     A titan is a level 10 creature entered by a soul transfer (SoulVsl_Titan).
 */
/******************************************************************************/
#ifndef DK_SOUL_DUEL_H
#define DK_SOUL_DUEL_H

#include "bflib_basics.h"
#include "globals.h"
#include "net_main.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
struct Packet;
struct SoulTransfer;
struct Thing;

void process_soul_duels(void);
TbBool creature_in_soul_duel(const struct Thing *thing);
TbBool soul_duel_shields(const struct Thing *target, const struct Thing *source);
TbBool soul_duel_blocks_packet(NetUserId user, const struct Packet *pckt);
struct Thing *get_team_titan(PlayerNumber plyr_idx);
/******************************************************************************/
#ifdef __cplusplus
}
#endif
#endif
