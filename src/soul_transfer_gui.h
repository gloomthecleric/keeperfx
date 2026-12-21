/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file soul_transfer_gui.h
 *     Header file for soul_transfer_gui.c.
 * @par Purpose:
 *     Gloomlight mode: what the Archon and Keeper see of a soul transfer.
 * @par Comment:
 *     Local only. Nothing here changes the synced game state.
 */
/******************************************************************************/
#ifndef DK_SOUL_TRANSFER_GUI_H
#define DK_SOUL_TRANSFER_GUI_H

#include "bflib_basics.h"
#include "globals.h"
#include "net_main.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
struct Thing;
struct TbSprite;
struct GuiMenu;

extern struct GuiMenu soul_transfer_menu;
extern struct GuiMenu soul_transfer_pick_menu;

TbBool soul_transfer_keeper_inputs(void);
TbBool soul_transfer_archon_inputs(void);
void soul_transfer_hint(NetUserId user, const char *fmt_str, ...);
void soul_transfer_smack_back(NetUserId archon);
void soul_transfer_cooldown_alarm(NetUserId archon);
void draw_soul_transfer_hud(void);
void soul_titan_announce(PlayerNumber plyr_idx);
void soul_duel_announce_start(void);
void soul_duel_announce_end(PlayerNumber winner);
void soul_duel_update_music(TbBool any_duel);
void draw_soul_transfer_spectacle(void);
TbBool soul_vessel_glow(const struct Thing *thing, TbPixel *colour);
const struct TbSprite *soul_transfer_marker_sprite(const struct Thing *thing);
/******************************************************************************/
#ifdef __cplusplus
}
#endif
#endif
