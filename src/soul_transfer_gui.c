/******************************************************************************/
// Free implementation of Bullfrog's Dungeon Keeper strategy game.
/******************************************************************************/
/** @file soul_transfer_gui.c
 *     Gloomlight mode: what the Archon and Keeper see of a soul transfer.
 * @par Purpose:
 *     - A status box in the free area below the side panel: the Archon's cooldown, readiness
 *       and current pick, or the Keeper's view of its Archon and of a pending request.
 *     - The Archon's chooser window: its creatures with their prices, and matching sacrifices.
 *     - The Keeper's popup, comparing the requested pair and showing the price.
 *     - Markers in the thought cloud over the vessel (Possess icon) and the sacrifice (Temple icon).
 *     - The "smacked back" feedback when the Keeper refuses, and the cooldown alarm.
 *     - The spectacle for all players: the banner when a titan appears, and the health bars,
 *       banners and music of single combat (soul_duel.c).
 *     - Short personal hints for the Archon.
 * @par Comment:
 *     Local only. Everything reads the synced state but never changes it.
 *     TODO: the texts are hardcoded English; move them to translated GUI strings.
 */
/******************************************************************************/
#include "pre_inc.h"
#include "kfx/renderer/RendererManager.h"
#include "soul_transfer_gui.h"

#include "bflib_fileio.h"
#include "bflib_keybrd.h"
#include "bflib_sndlib.h"
#include "bflib_sound.h"
#include "bflib_sprfnt.h"
#include "bflib_vidraw.h"
#include "bflib_video.h"
#include "config.h"
#include "config_creature.h"
#include "config_keeperfx.h"
#include "config_magic.h"
#include "config_sounds.h"
#include "config_strings.h"
#include "config_terrain.h"
#include "creature_control.h"
#include "creature_graphics.h"
#include "custom_sprites.h"
#include "dungeon_data.h"
#include "front_input.h"
#include "frontend.h"
#include "frontmenu_ingame_evnt.h"
#include "frontmenu_ingame_tabs.h"
#include "sprites.h"
#include "game_legacy.h"
#include "gui_draw.h"
#include "gui_frontbtns.h"
#include "gui_frontmenu.h"
#include "gui_msgs.h"
#include "kjm_input.h"
#include "packets.h"
#include "player_data.h"
#include "player_instances.h"
#include "room_data.h"
#include "net_game.h"
#include "soul_duel.h"
#include "soul_transfer.h"
#include "sounds.h"
#include "thing_creature.h"
#include "thing_data.h"
#include "user_roles.h"
#include "vidfade.h"
#include <stdarg.h>
#include "post_inc.h"

#ifdef __cplusplus
extern "C" {
#endif
/******************************************************************************/
#define SOUL_TRANSFER_HINT_SECONDS 4
#define SOUL_TRANSFER_SMACK_PAIN 8
#define SOUL_TRANSFER_HUD_LINES 6
#define POPUP_TEXT_LINES 15 /* text lines that fit the height of the Keeper's popup */
#define SOUL_TRANSFER_HUD_LINE_LEN 96

/** Side panel place filler sprite, and the bevelled rim around its recessed area, in sprite units. */
#define PLACEFILLER_WIDTH 140
#define PLACEFILLER_HEIGHT 80
#define PLACEFILLER_RIM 10

/** Palette colours, as colours[red][green][blue] with components 0..15. */
#define COLOUR_BUTTON_FRAME      colours[13][9][2]  /* amber, like the popup's ornate border */
#define COLOUR_ROW_HOVER         colours[7][5][2]
#define COLOUR_ROW_BACKGROUND    colours[0][0][0]
#define COLOUR_TEXT_DIM          colours[6][6][6]
#define COLOUR_TEXT_WARNING      colours[15][15][0]  /* yellow: the font itself is orange */
#define COLOUR_COUNTDOWN_EMPTY   colours[0][0][0]
#define COLOUR_COUNTDOWN         colours[15][0][0]
#define COLOUR_COUNTDOWN_FLASH   colours[15][15][0]
#define COLOUR_IMP_GLOW_DIM      colours[13][9][2]  /* gold */
#define COLOUR_IMP_GLOW_MID      colours[15][12][3]
#define COLOUR_IMP_GLOW_BRIGHT   colours[15][15][9]
#define COLOUR_VESSEL_GLOW_DIM    colours[7][0][0]  /* blood red */
#define COLOUR_VESSEL_GLOW_MID    colours[11][0][0]
#define COLOUR_VESSEL_GLOW_BRIGHT colours[15][2][1]

/** The glow of a vessel pulses dim, mid, bright, mid. */
#define GLOW_PULSE_STEPS 4
#define GLOW_STEP_TURNS 3

/** The banner all players see: how long it stays (shorter when the fighters need to see), and how often it changes colour. */
#define BANNER_SECONDS 6
#define BANNER_SECONDS_FIGHT 2
#define BANNER_FLASH_TURNS 6
#define BANNER_TEXT_SCALE 2
#define COLOUR_BANNER_BRIGHT     colours[15][15][4]
#define COLOUR_BANNER_DARK       colours[15][4][2]
#define COLOUR_BANNER_BOX        colours[0][0][0]

/** The battle music of single combat, in fxdata: another file in the music folder would shift the numbered tracks. */
#define DUEL_MUSIC_FILE "soulduel.ogg"

/** The countdown bar flashes during its last seconds. */
#define COUNTDOWN_FLASH_SECONDS 2
#define COUNTDOWN_FLASH_TURNS 4

static char hint_text[SOUL_TRANSFER_HUD_LINE_LEN];
static GameTurn hint_until_turn = 0;

/** A short personal hint, shown in the status box of the local user for a few seconds. */
void soul_transfer_hint(NetUserId user, const char *fmt_str, ...)
{
    if ((user < 0) || !is_local_user(user)) {
        return;
    }
    va_list val;
    va_start(val, fmt_str);
    vsnprintf(hint_text, sizeof(hint_text), fmt_str, val);
    va_end(val);
    hint_until_turn = get_gameturn() + SOUL_TRANSFER_HINT_SECONDS * turns_per_second;
}

/** The Keeper refused: the Archon's screen flashes red and it hears a slap. */
void soul_transfer_smack_back(NetUserId archon)
{
    PaletteApplyPainToUser(archon, SOUL_TRANSFER_SMACK_PAIN);
    play_user_sample(archon, get_power_model_stats(PwrK_SLAP)->select_sound_idx);
    soul_transfer_hint(archon, "Refused! Soul smacked back");
}

/** The cooldown is about to end: the Archon hears the alarm bell. */
void soul_transfer_cooldown_alarm(NetUserId archon)
{
    play_user_sample(archon, snd_alarm);
}

/******************************************************************************/

static const struct UserState *local_team_user(PlayerNumber *plyr_idx, const struct SoulTransfer **st)
{
    const struct UserState *ustate = get_user_state(get_local_user());
    if (user_state_invalid(ustate) || (ustate->player_id < 0) || (ustate->player_id >= PLAYERS_COUNT)) {
        return NULL;
    }
    if (seat_user_with_role(ustate->player_id, UsrRole_Archon) < 0) {
        return NULL; // no Gloomlight on this team
    }
    *st = get_team_soul_transfer(ustate->player_id);
    if (*st == NULL) {
        return NULL;
    }
    *plyr_idx = ustate->player_id;
    return ustate;
}

static const struct Thing *pair_creature(ThingIndex idx, GameTurn creation, PlayerNumber plyr_idx)
{
    if (idx == 0) {
        return NULL;
    }
    const struct Thing *thing = thing_get(idx);
    if (!thing_exists(thing) || !thing_is_creature(thing) || (thing->creation_turn != creation) || (thing->owner != plyr_idx)) {
        return NULL;
    }
    return thing;
}

/** "Dragon L5" */
static void creature_short_name(const struct Thing *thing, char *buf, size_t size)
{
    const struct CreatureModelConfig *crconf = creature_stats_get_from_thing(thing);
    const struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
    snprintf(buf, size, "%s L%d", get_string(crconf->namestr_idx), (int)cctrl->exp_level + 1);
}

/** One line of text in a box, with the current font. Any other flag than Lb_TEXT_ONE_COLOR ignores the colour. */
static void draw_text_line(long x, long y, long w, int tx_units_per_px, unsigned long flags, TbPixel colour, const char *text)
{
    RendererSetDrawFlags(flags);
    RendererSetDrawColour(colour);
    LbTextSetWindow(x, y, w, LbTextLineHeight() * tx_units_per_px / 16);
    LbTextDrawResized(0, 0, tx_units_per_px, text);
    RendererSetDrawFlags(0);
}

/** "Cost 4230 gold (you have 3200)" */
static void cost_text(const struct Thing *target, const char *owner, char *buf, size_t size)
{
    snprintf(buf, size, "Cost %d gold (%s %d)", (int)soul_transfer_cost(target), owner,
        (int)get_players_num_dungeon(target->owner)->total_money_owned);
}

static TbBool local_user_is_typing(void)
{
    return flag_is_set(get_local_user_state()->init_flags, UsrIF_NewMPMessage);
}

static int seconds_left(GameTurn deadline)
{
    GameTurn now = get_gameturn();
    if ((deadline <= now) || (turns_per_second <= 0)) {
        return 0;
    }
    return (int)((deadline - now + turns_per_second - 1) / turns_per_second);
}

/** Where the side panel's "place filler" frame is drawn, if it is (same scale and condition as draw_placefiller()). */
static TbBool get_placefiller_frame(long *frame_x, long *frame_y, long *frame_w, long *frame_h)
{
    const MenuNumber mnu_idx = menu_id_to_number(GMnu_MAIN);
    if (mnu_idx == MENU_INVALID_ID) {
        return false;
    }
    const struct GuiMenu *gmnu = get_active_menu(mnu_idx);
    const unsigned char placefill_threshold = (RendererPhysicalHeight() >= 400) ? 80 : 40;
    if (RendererPhysicalHeight() - gmnu->height < placefill_threshold) {
        return false;
    }
    const int fs_units_per_px = (gmnu->height * 16 + 8) / LbTiledSpriteHeight(&status_panel);
    const struct TbSprite *spr = get_panel_sprite(GPS_rpanel_rpanel_extra);
    *frame_x = 0;
    *frame_y = gmnu->pos_y + gmnu->height;
    *frame_w = spr->SWidth * fs_units_per_px / 16;
    *frame_h = spr->SHeight * fs_units_per_px / 16;
    return (*frame_w > 0) && (*frame_h > 0);
}

/** Draws the lines inside the side panel's place filler frame, shrinking the text to fit it.
 * Without that frame (short window or hidden panel), draws its own box in the bottom-left corner of the view. */
static void draw_status_box(char lines[][SOUL_TRANSFER_HUD_LINE_LEN], int count)
{
    if (count <= 0) {
        return;
    }
    LbTextSetFont(winfont);
    int tx_units_per_px = font_size_units_per_px(chat_font_size);
    long text_w = 1;
    for (int i = 0; i < count; i++) {
        text_w = max(text_w, (long)LbTextStringWidth(lines[i]));
    }
    long box_x;
    long box_y;
    long box_w;
    long box_h;
    long frame_x;
    long frame_y;
    long frame_w;
    long frame_h;
    if (get_placefiller_frame(&frame_x, &frame_y, &frame_w, &frame_h)) {
        box_x = frame_x + frame_w * PLACEFILLER_RIM / PLACEFILLER_WIDTH;
        box_w = frame_w * (PLACEFILLER_WIDTH - 2 * PLACEFILLER_RIM) / PLACEFILLER_WIDTH;
        box_y = frame_y + frame_h * PLACEFILLER_RIM / PLACEFILLER_HEIGHT;
        box_h = frame_h * (PLACEFILLER_HEIGHT - 2 * PLACEFILLER_RIM) / PLACEFILLER_HEIGHT;
        if (text_w * tx_units_per_px / 16 > box_w) {
            tx_units_per_px = (int)(box_w * 16 / text_w);
        }
        if (count * LbTextLineHeight() * tx_units_per_px / 16 > box_h) {
            tx_units_per_px = (int)(box_h * 16 / (count * LbTextLineHeight()));
        }
        tx_units_per_px = max(4, tx_units_per_px);
    } else {
        const long margin = 6 * units_per_pixel_ui / 16;
        const long pad = 6 * units_per_pixel_ui / 16;
        box_w = text_w * tx_units_per_px / 16 + 2 * pad;
        box_h = count * LbTextLineHeight() * tx_units_per_px / 16 + 2 * pad;
        const MenuNumber mnu_idx = menu_id_to_number(GMnu_MAIN);
        box_x = margin;
        if (mnu_idx != MENU_INVALID_ID) {
            const struct GuiMenu *gmnu = get_active_menu(mnu_idx);
            box_x = gmnu->pos_x + gmnu->width + margin;
        }
        box_y = MyScreenHeight - box_h - margin;
        draw_slab64k(box_x, box_y, units_per_pixel, box_w, box_h);
    }
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    const long text_top = box_y + (box_h - count * line_h) / 2;
    RendererSetDrawFlags(Lb_TEXT_HALIGN_CENTER);
    for (int i = 0; i < count; i++) {
        LbTextSetWindow(box_x, text_top + i * line_h, box_w, line_h);
        LbTextDrawResized(0, 0, tx_units_per_px, lines[i]);
    }
    RendererSetDrawFlags(0);
    LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
}

/** Draws the soul transfer status of the local user, if its team plays Gloomlight. */
void draw_soul_transfer_hud(void)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const struct UserState *ustate = local_team_user(&plyr_idx, &st);
    if (ustate == NULL) {
        return;
    }
    char lines[SOUL_TRANSFER_HUD_LINES][SOUL_TRANSFER_HUD_LINE_LEN];
    int count = 0;
    char name[64];
    const int seconds = seconds_left(st->phase_deadline);
    const struct Thing *target = pair_creature(st->target_idx, st->target_creation, plyr_idx);
    const struct Thing *sacrifice = pair_creature(st->sacrifice_idx, st->sacrifice_creation, plyr_idx);
    if (ustate->role == UsrRole_Archon)
    {
        if ((ustate->view_type == PVT_CreatureContrl) || (ustate->view_type == PVT_CreaturePasngr)) {
            // inside a vessel: only a free imp leaves something to wait for
            if (st->phase == SoulTr_Cooldown) {
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Soul transfer in %d:%02d", seconds / 60, seconds % 60);
            } else if (st->phase == SoulTr_Ready) {
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Soul transfer ready");
            }
            if (get_gameturn() < hint_until_turn) {
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "%s", hint_text);
            }
            draw_status_box(lines, count);
            return;
        }
        switch (st->phase)
        {
        case SoulTr_Cooldown:
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Soul transfer");
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "in %d:%02d", seconds / 60, seconds % 60);
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "[Y] see prices");
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Imps are free");
            break;
        case SoulTr_Ready:
            if (target != NULL) {
                creature_short_name(target, name, sizeof(name));
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Vessel: %s", name);
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Cost %d gold", (int)soul_transfer_cost(target));
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Sacrifice another %s",
                    get_string(creature_stats_get_from_thing(target)->namestr_idx));
            } else {
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Soul transfer ready");
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "[Y] choose a vessel");
                snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Imps are free");
            }
            break;
        case SoulTr_AwaitKeeper:
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Waiting for Keeper");
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "%ds", seconds);
            break;
        default:
            return;
        }
        if (get_gameturn() < hint_until_turn) {
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "%s", hint_text);
        }
    } else
    {
        switch (st->phase)
        {
        case SoulTr_AwaitKeeper:
            if ((target == NULL) || (sacrifice == NULL) || menu_is_active(GMnu_SOUL_TRANSFER)) {
                return; // the popup shows the request
            }
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "SOUL TRANSFER");
            creature_short_name(target, name, sizeof(name));
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Vessel: %s", name);
            creature_short_name(sacrifice, name, sizeof(name));
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Sacrifice: %s", name);
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, soul_transfer_affordable(target) ? "Cost %d gold" : "Cost %d: too little gold!",
                (int)soul_transfer_cost(target));
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "[Y] yes  [N] no  %ds", seconds);
            break;
        case SoulTr_Cooldown:
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Archon");
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "ready in %d:%02d", seconds / 60, seconds % 60);
            break;
        case SoulTr_Ready:
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Archon");
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "ready");
            break;
        case SoulTr_Possessing:
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "Archon");
            snprintf(lines[count++], SOUL_TRANSFER_HUD_LINE_LEN, "possessing");
            break;
        default:
            return;
        }
    }
    draw_status_box(lines, count);
}

/******************************************************************************/
// The Keeper's comparison popup (GMnu_SOUL_TRANSFER): vessel and sacrifice side by side,
// a countdown bar, and approve / refuse buttons. Not modal: the Keeper keeps playing around it.
// Y and N are its hotkeys and also work while it isn't shown (eg. while the Keeper possesses).

/** The deadline of the request the local Keeper already answered, so the popup doesn't reopen
 * in the turns before the answer is processed. */
static GameTurn answered_deadline = 0;
/** An answer waiting for a free packet action slot: -1 none, 0 refuse, 1 approve. */
static int pending_answer = -1;

static void queue_answer(TbBool approve)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    if ((local_team_user(&plyr_idx, &st) == NULL) || !soul_transfer_awaits_local_keeper()) {
        return;
    }
    answered_deadline = st->phase_deadline;
    pending_answer = approve ? 1 : 0;
}

static void soul_transfer_popup_approve(struct GuiButton *gbtn)
{
    SYNCLOG("Soul transfer popup: approve clicked");
    queue_answer(true);
}

static void soul_transfer_popup_refuse(struct GuiButton *gbtn)
{
    SYNCLOG("Soul transfer popup: refuse clicked");
    queue_answer(false);
}

/** The approve / refuse button: the usual button sprite, plus a gold frame around its clickable area
 * while the mouse is over it. */
static void draw_soul_transfer_answer_button(struct GuiButton *gbtn)
{
    gui_area_normal_button(gbtn);
    if (((gbtn->flags & LbBtnF_MouseOver) == 0) || ((gbtn->flags & LbBtnF_Enabled) == 0)) {
        return;
    }
    const unsigned long flags_mem = RendererGetDrawFlags();
    RendererSetDrawFlags(0);
    const long t = max(2L, (long)(2 * units_per_pixel_ui / 16));
    const long x = gbtn->pos_x - t;
    const long y = gbtn->pos_y - t;
    const long w = gbtn->width + 2 * t;
    const long h = gbtn->height + 2 * t;
    const TbPixel gold = COLOUR_BUTTON_FRAME;
    LbDrawBox(x, y, w, t, gold);
    LbDrawBox(x, y + h - t, w, t, gold);
    LbDrawBox(x, y, t, h, gold);
    LbDrawBox(x + w - t, y, t, h, gold);
    RendererSetDrawFlags(flags_mem);
}

/** Draws one side of the comparison: label, portrait in a hex frame, name, level, value and health. */
static void draw_popup_creature(const struct Thing *thing, const char *label, long x, long y, long w, long h, int tx_units_per_px)
{
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    RendererSetDrawFlags(Lb_TEXT_HALIGN_CENTER);
    LbTextSetWindow(x, y, w, line_h);
    LbTextDrawResized(0, 0, tx_units_per_px, label);
    long text_y = y + line_h;
    // portrait, framed like the creature query panel
    const struct TbSprite *frame = get_panel_sprite(GPS_rpanel_frame_double_hex_med);
    long frame_w = w * 55 / 100;
    long frame_h = h - 5 * line_h;
    if ((frame != NULL) && (frame->SWidth > 0) && (frame->SHeight > 0) && (frame_h > 0)) {
        int ps_units_per_px = min((int)(frame_w * 16 / frame->SWidth), (int)(frame_h * 16 / frame->SHeight));
        frame_w = frame->SWidth * ps_units_per_px / 16;
        frame_h = frame->SHeight * ps_units_per_px / 16;
        const long frame_x = x + (w - frame_w) / 2;
        const long frame_y = text_y + line_h / 4;
        const long spr_idx = get_creature_model_graphics(thing->model, CGI_QuerySymbol);
        if (spr_idx > 0) {
            const struct TbSprite *portrait = get_button_sprite_for_player(spr_idx, thing->owner);
            if ((portrait != NULL) && (portrait->SWidth > 0)) {
                const int bs_units_per_px = (frame_w * 67 / 100) * 16 / portrait->SWidth;
                const long pw = portrait->SWidth * bs_units_per_px / 16;
                const long ph = portrait->SHeight * bs_units_per_px / 16;
                LbSpriteDrawResized(frame_x + (frame_w - pw) / 2, frame_y + (frame_h - ph) / 2, bs_units_per_px, portrait);
            }
        }
        draw_gui_panel_sprite_left(frame_x, frame_y, ps_units_per_px, GPS_rpanel_frame_double_hex_med);
        text_y = frame_y + frame_h + line_h / 4;
    }
    const struct CreatureModelConfig *crconf = creature_stats_get_from_thing(thing);
    const struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
    const long health_pct = (cctrl->max_health > 0) ? (100 * (long)thing->health / cctrl->max_health) : 0;
    char text[SOUL_TRANSFER_HUD_LINE_LEN];
    const char *lines[4];
    char level_text[32];
    char worth_text[48];
    char health_text[32];
    snprintf(level_text, sizeof(level_text), "Level %d", (int)cctrl->exp_level + 1);
    snprintf(worth_text, sizeof(worth_text), "Worth %ld", get_creature_thing_score(thing));
    snprintf(health_text, sizeof(health_text), "Health %ld%%", health_pct);
    snprintf(text, sizeof(text), "%s", get_string(crconf->namestr_idx));
    lines[0] = text;
    lines[1] = level_text;
    lines[2] = worth_text;
    lines[3] = health_text;
    for (int i = 0; i < 4; i++) {
        LbTextSetWindow(x, text_y + i * line_h, w, line_h);
        LbTextDrawResized(0, 0, tx_units_per_px, lines[i]);
    }
    RendererSetDrawFlags(0);
}

/** Draw callback of the popup's information area. */
static void draw_soul_transfer_popup(struct GuiButton *gbtn)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    if ((local_team_user(&plyr_idx, &st) == NULL) || (st->phase != SoulTr_AwaitKeeper)) {
        return;
    }
    const struct Thing *target = pair_creature(st->target_idx, st->target_creation, plyr_idx);
    const struct Thing *sacrifice = pair_creature(st->sacrifice_idx, st->sacrifice_creation, plyr_idx);
    if ((target == NULL) || (sacrifice == NULL)) {
        return;
    }
    LbTextSetFont(winfont);
    // the font height decides everything else; the widest block of text is about 12 characters per column
    int tx_units_per_px = gbtn->height * 16 / (POPUP_TEXT_LINES * LbTextLineHeight());
    tx_units_per_px = max(4, tx_units_per_px);
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    const long x = gbtn->scr_pos_x;
    const long y = gbtn->scr_pos_y;
    const long w = gbtn->width;
    const long h = gbtn->height;
    // title
    RendererSetDrawFlags(Lb_TEXT_HALIGN_CENTER);
    LbTextSetWindow(x, y, w, line_h);
    LbTextDrawResized(0, 0, tx_units_per_px, "SOUL TRANSFER");
    RendererSetDrawFlags(0);
    // the two creatures, with room left for the price and the countdown below them
    const long body_y = y + line_h * 3 / 2;
    const long body_h = h - line_h * 3 / 2 - line_h * 9 / 2;
    const long price_y = body_y + body_h + line_h / 2;
    draw_popup_creature(target, "Vessel", x, body_y, w / 2, body_h, tx_units_per_px);
    draw_popup_creature(sacrifice, "Sacrifice", x + w / 2, body_y, w - w / 2, body_h, tx_units_per_px);
    // the price, and what happens without an answer
    char text[SOUL_TRANSFER_HUD_LINE_LEN];
    const TbBool affordable = soul_transfer_affordable(target);
    const unsigned long price_flags = Lb_TEXT_HALIGN_CENTER | (affordable ? 0 : Lb_TEXT_ONE_COLOR);
    cost_text(target, "you have", text, sizeof(text));
    draw_text_line(x, price_y, w, tx_units_per_px, price_flags, COLOUR_TEXT_WARNING, text);
    draw_text_line(x, price_y + line_h, w, tx_units_per_px, price_flags, COLOUR_TEXT_WARNING,
        affordable ? "No answer: both die" : "Refuse, or the vessel dies!");
    // countdown bar: full at the request, empty when time runs out
    const GameTurnDelta total = max((GameTurnDelta)1, game.conf.rules[plyr_idx].archon.soul_transfer_decision_time);
    const GameTurn now = get_gameturn();
    const GameTurnDelta left = (st->phase_deadline > now) ? (GameTurnDelta)(st->phase_deadline - now) : 0;
    const long bar_x = x + w / 10;
    const long bar_w = w - w / 5;
    const long bar_h = max(4L, line_h / 2);
    const long bar_y = y + h - line_h - bar_h - line_h / 4;
    LbDrawBox(bar_x, bar_y, bar_w, bar_h, COLOUR_COUNTDOWN_EMPTY);
    const long fill_w = bar_w * left / total;
    if (fill_w > 0) {
        const TbBool flash = (left < COUNTDOWN_FLASH_SECONDS * turns_per_second) && ((now / COUNTDOWN_FLASH_TURNS) % 2 == 0);
        LbDrawBox(bar_x, bar_y, fill_w, bar_h, flash ? COLOUR_COUNTDOWN_FLASH : COLOUR_COUNTDOWN);
    }
    snprintf(text, sizeof(text), "[Y] approve   %ds   [N] refuse", seconds_left(st->phase_deadline));
    RendererSetDrawFlags(Lb_TEXT_HALIGN_CENTER);
    LbTextSetWindow(x, y + h - line_h, w, line_h);
    LbTextDrawResized(0, 0, tx_units_per_px, text);
    RendererSetDrawFlags(0);
    LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
}

struct GuiButtonInit soul_transfer_buttons[] = {
  { 0,  0, 0, 0, NULL,                      NULL, NULL, 0,  10,  10,  10,  10, 300, 232, draw_soul_transfer_popup, 0, GUIStr_Empty, 0, {0}, 0, NULL },
  // The tick/cross sprites have empty space above the glyph: drawn from scr_pos, the visible glyph sits about
  // (+2,+34) lower. Armageddon's confirmation uses (+2,+34) and 46x32; ours is trimmed to (+2,+32) and 46x28 so
  // the hover frame hugs the glyph (32 tall ran past its bottom edge).
  { 0,  0, 0, 1, soul_transfer_popup_refuse,  NULL, NULL, 0,  90, 250,  92, 282,  46,  28, draw_soul_transfer_answer_button, 46, GUIStr_Empty, 0, {0}, 0, NULL },
  { 0,  0, 0, 1, soul_transfer_popup_approve, NULL, NULL, 0, 184, 250, 186, 282,  46,  28, draw_soul_transfer_answer_button, 48, GUIStr_Empty, 0, {0}, 0, NULL },
  {-1,  0, 0, 0, NULL,                      NULL, NULL, 0,   0,   0,   0,   0,   0,   0, NULL,                     0, 0,            0, {0}, 0, NULL },
};

// Monopoly like the Armageddon confirmation: while it's up only its buttons take clicks (other menus' buttons
// could otherwise take them). Clicks on the dungeon itself still work.
struct GuiMenu soul_transfer_menu =
 { GMnu_SOUL_TRANSFER, 0, 4, soul_transfer_buttons, POS_GAMECTR, POS_GAMECTR, 320, 292, gui_pretty_background, 0, NULL, NULL, 0, 1, 0,};

/** Local input of the Keeper each frame: opens or closes the popup, sends a queued answer, handles Y/N.
 * @return True if a key was used. */
TbBool soul_transfer_keeper_inputs(void)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const struct UserState *ustate = local_team_user(&plyr_idx, &st);
    const TbBool awaiting = (ustate != NULL) && soul_transfer_awaits_local_keeper();
    const TbBool unanswered = awaiting && (st->phase_deadline != answered_deadline);
    const TbBool show = unanswered && (ustate->view_type != PVT_CreatureContrl) && (ustate->view_type != PVT_CreaturePasngr);
    if (show && !menu_is_active(GMnu_SOUL_TRANSFER)) {
        turn_on_menu(GMnu_SOUL_TRANSFER);
    } else if (!show && menu_is_active(GMnu_SOUL_TRANSFER)) {
        turn_off_menu(GMnu_SOUL_TRANSFER);
    }
    if (pending_answer >= 0) {
        struct PlayerInfo *player = get_my_player();
        if (!awaiting) {
            pending_answer = -1;
        } else if (get_players_packet_action(player) == PckA_None) {
            set_players_packet_action(player, PckA_SoulTransferAnswer, pending_answer, 0, 0, 0);
            pending_answer = -1;
        }
    }
    if (!unanswered || local_user_is_typing()) {
        return false;
    }
    if (is_key_pressed(KC_Y, KMod_NONE)) {
        clear_key_pressed(KC_Y);
        queue_answer(true);
        return true;
    }
    if (is_key_pressed(KC_N, KMod_NONE)) {
        clear_key_pressed(KC_N);
        queue_answer(false);
        return true;
    }
    return false;
}

/******************************************************************************/
// The Archon's chooser (GMnu_SOUL_TRANSFER_PICK): on the left the creatures it may enter, with their
// prices; on the right the creatures that can be sacrificed for the selected one. The tick sends the
// pair to the Keeper. Y opens and closes it. It can be opened during the cooldown to compare prices.
// The selection is local; clicking a creature on the map still picks the vessel too.

#define PICK_ROWS 7
#define PICK_LIST_MAX 255

enum PickColumnKind {
    PickCol_Vessel = 0,
    PickCol_Sacrifice,
    PickCol_Count,
};

struct PickEntry {
    ThingIndex idx;
    GameTurn creation;
    TbBool usable; /**< A vessel without any matching sacrifice is listed, but can't be selected. */
};

struct PickColumn {
    struct PickEntry entries[PICK_LIST_MAX];
    int count;
    int scroll; /**< Index of the entry in the first row. */
    ThingIndex selected_idx;
    GameTurn selected_creation;
};

static struct PickColumn pick_columns[PickCol_Count];
/** The synced vessel (picked on the map) the chooser has seen last, to notice a new one. */
static ThingIndex pick_seen_target = 0;
/** A chosen pair waiting for a free packet action slot. */
static TbBool pick_request_pending = false;

/** Rows and arrows hold their column in btype_value / 16, and their row (or arrow direction) in btype_value % 16. */
#define PICK_BUTTON(column, item) ((column) * 16 + (item))

static struct PickColumn *button_column(const struct GuiButton *gbtn)
{
    return &pick_columns[((gbtn->btype_value & LbBFeF_IntValueMask) / 16) % PickCol_Count];
}

static int button_item(const struct GuiButton *gbtn)
{
    return (gbtn->btype_value & LbBFeF_IntValueMask) % 16;
}

/** The creature selected in a column, or NULL if there's none or it's gone. */
static const struct Thing *selected_creature(enum PickColumnKind column, PlayerNumber plyr_idx)
{
    return pair_creature(pick_columns[column].selected_idx, pick_columns[column].selected_creation, plyr_idx);
}

static void select_creature(enum PickColumnKind column, const struct Thing *thing)
{
    pick_columns[column].selected_idx = (thing != NULL) ? thing->index : 0;
    pick_columns[column].selected_creation = (thing != NULL) ? thing->creation_turn : 0;
}

/** The most valuable vessels come first, but the cheapest sacrifices. Equal ones keep a steady order. */
static TbBool listed_before(const struct Thing *thing, const struct Thing *other, enum PickColumnKind column)
{
    const GoldAmount cost = soul_transfer_cost(thing);
    const GoldAmount other_cost = soul_transfer_cost(other);
    const long value = get_creature_thing_score(thing);
    const long other_value = get_creature_thing_score(other);
    if (cost != other_cost) {
        return (column == PickCol_Vessel) ? (cost > other_cost) : (cost < other_cost);
    }
    if (value != other_value) {
        return (column == PickCol_Vessel) ? (value > other_value) : (value < other_value);
    }
    if (thing->model != other->model) {
        return thing->model < other->model;
    }
    return thing->index < other->index;
}

static void insert_entry(struct PickColumn *col, const struct Thing *thing, enum PickColumnKind column)
{
    if (col->count >= PICK_LIST_MAX) {
        return;
    }
    int pos = col->count;
    while ((pos > 0) && listed_before(thing, thing_get(col->entries[pos - 1].idx), column)) {
        col->entries[pos] = col->entries[pos - 1];
        pos--;
    }
    col->entries[pos].idx = thing->index;
    col->entries[pos].creation = thing->creation_turn;
    col->entries[pos].usable = true;
    col->count++;
}

static void clamp_scroll(struct PickColumn *col)
{
    col->scroll = max(0, min(col->scroll, col->count - PICK_ROWS));
}

/** Lists the team's creatures that can be vessels, and the sacrifices for the selected one. */
static void update_pick_lists(PlayerNumber plyr_idx)
{
    static ThingIndex candidates[CREATURES_COUNT];
    int candidates_count = 0;
    struct PickColumn *vessels = &pick_columns[PickCol_Vessel];
    struct PickColumn *sacrifices = &pick_columns[PickCol_Sacrifice];
    vessels->count = 0;
    sacrifices->count = 0;
    unsigned long k = 0;
    int i = get_players_num_dungeon(plyr_idx)->creatr_list_start;
    while (i != 0)
    {
        const struct Thing *thing = thing_get(i);
        const struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
        if (thing_is_invalid(thing) || creature_control_invalid(cctrl)) {
            ERRORLOG("Jump to invalid creature detected");
            break;
        }
        i = cctrl->players_next_creature_idx;
        if (soul_transfer_can_be_sacrificed(thing, plyr_idx) && (candidates_count < CREATURES_COUNT)) {
            candidates[candidates_count++] = thing->index;
        }
        if (soul_transfer_can_be_vessel(thing, plyr_idx)) {
            insert_entry(vessels, thing, PickCol_Vessel);
        }
        k++;
        if (k > CREATURES_COUNT) {
            ERRORLOG("Infinite loop detected when sweeping creatures list");
            break;
        }
    }
    // a vessel or sacrifice that stopped being available is no longer selected
    const struct Thing *target = selected_creature(PickCol_Vessel, plyr_idx);
    if ((target != NULL) && !soul_transfer_can_be_vessel(target, plyr_idx)) {
        target = NULL;
    }
    select_creature(PickCol_Vessel, target);
    const struct Thing *sacrifice = selected_creature(PickCol_Sacrifice, plyr_idx);
    if ((sacrifice != NULL) && ((target == NULL) || !soul_transfer_can_be_sacrificed(sacrifice, plyr_idx)
     || !soul_transfer_sacrifice_matches(target, sacrifice))) {
        sacrifice = NULL;
    }
    select_creature(PickCol_Sacrifice, sacrifice);
    for (int n = 0; n < vessels->count; n++) {
        struct PickEntry *entry = &vessels->entries[n];
        entry->usable = false;
        for (int c = 0; (c < candidates_count) && !entry->usable; c++) {
            entry->usable = soul_transfer_sacrifice_matches(thing_get(entry->idx), thing_get(candidates[c]));
        }
    }
    for (int c = 0; (target != NULL) && (c < candidates_count); c++) {
        const struct Thing *thing = thing_get(candidates[c]);
        if (soul_transfer_sacrifice_matches(target, thing)) {
            insert_entry(sacrifices, thing, PickCol_Sacrifice);
        }
    }
    clamp_scroll(vessels);
    clamp_scroll(sacrifices);
}

static const struct PickEntry *button_entry(const struct GuiButton *gbtn)
{
    const struct PickColumn *col = button_column(gbtn);
    const int n = col->scroll + button_item(gbtn);
    return (n < col->count) ? &col->entries[n] : NULL;
}

static void pick_row_clicked(struct GuiButton *gbtn)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const struct PickEntry *entry = button_entry(gbtn);
    if ((entry == NULL) || !entry->usable || (local_team_user(&plyr_idx, &st) == NULL)) {
        return;
    }
    const struct Thing *thing = pair_creature(entry->idx, entry->creation, plyr_idx);
    if (thing == NULL) {
        return;
    }
    const enum PickColumnKind column = (button_column(gbtn) == &pick_columns[PickCol_Vessel]) ? PickCol_Vessel : PickCol_Sacrifice;
    if ((column == PickCol_Vessel) && (selected_creature(PickCol_Vessel, plyr_idx) != thing)) {
        select_creature(PickCol_Sacrifice, NULL);
        pick_columns[PickCol_Sacrifice].scroll = 0;
    }
    select_creature(column, thing);
}

static void pick_row_maintain(struct GuiButton *gbtn)
{
    const struct PickEntry *entry = button_entry(gbtn);
    set_flag_value(gbtn->flags, LbBtnF_Enabled, (entry != NULL) && entry->usable);
}

static void pick_arrow_clicked(struct GuiButton *gbtn)
{
    struct PickColumn *col = button_column(gbtn);
    col->scroll += (button_item(gbtn) == 0) ? -1 : 1;
    clamp_scroll(col);
}

static void pick_arrow_maintain(struct GuiButton *gbtn)
{
    const struct PickColumn *col = button_column(gbtn);
    const TbBool can_scroll = (button_item(gbtn) == 0) ? (col->scroll > 0) : (col->scroll < col->count - PICK_ROWS);
    set_flag_value(gbtn->flags, LbBtnF_Enabled, can_scroll);
}

static void pick_confirm_clicked(struct GuiButton *gbtn)
{
    pick_request_pending = true;
}

static void pick_cancel_clicked(struct GuiButton *gbtn)
{
    // the button closes the window by itself; it needs a callback for controller snapping
}

static void pick_confirm_maintain(struct GuiButton *gbtn)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const TbBool ready = (local_team_user(&plyr_idx, &st) != NULL) && (st->phase == SoulTr_Ready)
        && (selected_creature(PickCol_Vessel, plyr_idx) != NULL) && (selected_creature(PickCol_Sacrifice, plyr_idx) != NULL);
    set_flag_value(gbtn->flags, LbBtnF_Enabled, ready);
}

/** A row: portrait, name and level, then the price of a vessel or the health of a sacrifice. */
static void draw_pick_row(struct GuiButton *gbtn)
{
    const struct PickColumn *col = button_column(gbtn);
    const TbBool is_vessel = (col == &pick_columns[PickCol_Vessel]);
    const long x = gbtn->scr_pos_x;
    const long y = gbtn->scr_pos_y;
    const long w = gbtn->width;
    const long h = gbtn->height;
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const struct PickEntry *entry = button_entry(gbtn);
    const struct Thing *thing = NULL;
    if ((entry != NULL) && (local_team_user(&plyr_idx, &st) != NULL)) {
        thing = pair_creature(entry->idx, entry->creation, plyr_idx);
    }
    if (thing == NULL) {
        return;
    }
    const unsigned long flags_mem = RendererGetDrawFlags();
    RendererSetDrawFlags(0);
    const TbBool hover = entry->usable && ((gbtn->flags & LbBtnF_MouseOver) != 0);
    if ((col->selected_idx == entry->idx) && (col->selected_creation == entry->creation)) {
        const long t = max(1L, (long)(units_per_pixel_ui / 16));
        LbDrawBox(x - t, y - t, w + 2 * t, h + 2 * t, COLOUR_BUTTON_FRAME);
    }
    LbDrawBox(x, y, w, h, hover ? COLOUR_ROW_HOVER : COLOUR_ROW_BACKGROUND);
    long text_x = x + h / 4;
    const long spr_idx = get_creature_model_graphics(thing->model, CGI_QuerySymbol);
    const struct TbSprite *portrait = (spr_idx > 0) ? get_button_sprite_for_player(spr_idx, thing->owner) : NULL;
    if ((portrait != NULL) && (portrait->SHeight > 0)) {
        const int units = h * 16 / portrait->SHeight;
        LbSpriteDrawResized(x, y, units, portrait);
        text_x = x + portrait->SWidth * units / 16 + h / 4;
    }
    char name[64];
    char detail[32];
    creature_short_name(thing, name, sizeof(name));
    if (!is_vessel) {
        const struct CreatureControl *cctrl = creature_control_get_from_thing(thing);
        const long health_pct = (cctrl->max_health > 0) ? (100 * (long)thing->health / cctrl->max_health) : 0;
        snprintf(detail, sizeof(detail), "%ld%%", health_pct);
    } else if (entry->usable) {
        snprintf(detail, sizeof(detail), "%d", (int)soul_transfer_cost(thing));
    } else {
        snprintf(detail, sizeof(detail), "no pair");
    }
    // as large as the row allows, shrunk if the name and the detail don't fit next to each other
    LbTextSetFont(winfont);
    const long text_w = x + w - h / 4 - text_x;
    const long needed_w = max(1L, (long)(LbTextStringWidth(name) + LbTextStringWidth("  ") + LbTextStringWidth(detail)));
    int tx_units_per_px = h * 16 * 3 / (4 * LbTextLineHeight());
    tx_units_per_px = max(4, min(tx_units_per_px, (int)(text_w * 16 / needed_w)));
    const long text_y = y + (h - LbTextLineHeight() * tx_units_per_px / 16) / 2;
    const unsigned long dim = entry->usable ? 0 : Lb_TEXT_ONE_COLOR;
    draw_text_line(text_x, text_y, text_w, tx_units_per_px, Lb_TEXT_HALIGN_LEFT | dim, COLOUR_TEXT_DIM, name);
    if (is_vessel && entry->usable && !soul_transfer_affordable(thing)) {
        draw_text_line(text_x, text_y, text_w, tx_units_per_px, Lb_TEXT_HALIGN_RIGHT | Lb_TEXT_ONE_COLOR, COLOUR_TEXT_WARNING, detail);
    } else {
        draw_text_line(text_x, text_y, text_w, tx_units_per_px, Lb_TEXT_HALIGN_RIGHT | dim, COLOUR_TEXT_DIM, detail);
    }
    LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
    RendererSetDrawFlags(flags_mem);
}

/** Title and column headings. */
static void draw_pick_header(struct GuiButton *gbtn)
{
    LbTextSetFont(winfont);
    const int tx_units_per_px = max(4, gbtn->height * 16 / (2 * LbTextLineHeight()));
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    const long half_w = gbtn->width / 2;
    draw_text_line(gbtn->scr_pos_x, gbtn->scr_pos_y, gbtn->width, tx_units_per_px, Lb_TEXT_HALIGN_CENTER, 0, "SOUL TRANSFER");
    draw_text_line(gbtn->scr_pos_x, gbtn->scr_pos_y + line_h, half_w, tx_units_per_px, Lb_TEXT_HALIGN_CENTER, 0, "Vessel (gold)");
    draw_text_line(gbtn->scr_pos_x + half_w, gbtn->scr_pos_y + line_h, half_w, tx_units_per_px, Lb_TEXT_HALIGN_CENTER, 0, "Sacrifice (health)");
    LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
}

/** The price of the selection, and what's still missing or at risk. */
static void draw_pick_footer(struct GuiButton *gbtn)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    if (local_team_user(&plyr_idx, &st) == NULL) {
        return;
    }
    const struct Thing *target = selected_creature(PickCol_Vessel, plyr_idx);
    char cost_line[SOUL_TRANSFER_HUD_LINE_LEN];
    char hint_line[SOUL_TRANSFER_HUD_LINE_LEN];
    TbBool affordable = true;
    if (target == NULL) {
        snprintf(cost_line, sizeof(cost_line), "Your Keeper has %d gold", (int)get_players_num_dungeon(plyr_idx)->total_money_owned);
    } else {
        affordable = soul_transfer_affordable(target);
        cost_text(target, "Keeper has", cost_line, sizeof(cost_line));
    }
    if (st->phase == SoulTr_Cooldown) {
        const int seconds = seconds_left(st->phase_deadline);
        snprintf(hint_line, sizeof(hint_line), "Ready in %d:%02d", seconds / 60, seconds % 60);
    } else if (target == NULL) {
        snprintf(hint_line, sizeof(hint_line), "Choose a creature to enter");
    } else if (!affordable) {
        snprintf(hint_line, sizeof(hint_line), "Too little gold: unless refused, the vessel dies!");
    } else if (selected_creature(PickCol_Sacrifice, plyr_idx) == NULL) {
        snprintf(hint_line, sizeof(hint_line), "Choose another %s to sacrifice", get_string(creature_stats_get_from_thing(target)->namestr_idx));
    } else {
        snprintf(hint_line, sizeof(hint_line), "Ask the Keeper?");
    }
    LbTextSetFont(winfont);
    const int tx_units_per_px = max(4, gbtn->height * 16 / (2 * LbTextLineHeight()));
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    const unsigned long flags = Lb_TEXT_HALIGN_CENTER | (affordable ? 0 : Lb_TEXT_ONE_COLOR);
    draw_text_line(gbtn->scr_pos_x, gbtn->scr_pos_y, gbtn->width, tx_units_per_px, flags, COLOUR_TEXT_WARNING, cost_line);
    draw_text_line(gbtn->scr_pos_x, gbtn->scr_pos_y + line_h, gbtn->width, tx_units_per_px, flags, COLOUR_TEXT_WARNING, hint_line);
    LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
}

#define PICK_ROW_INIT(column, row, x) \
  { 0,  0, 0, 0, pick_row_clicked, NULL, NULL, PICK_BUTTON(column, row), x, 52 + 24 * (row), x, 52 + 24 * (row), 184, 22, \
    draw_pick_row, 0, GUIStr_Empty, 0, {0}, 0, pick_row_maintain }
#define PICK_COLUMN_INIT(column, x) \
  PICK_ROW_INIT(column, 0, x), PICK_ROW_INIT(column, 1, x), PICK_ROW_INIT(column, 2, x), PICK_ROW_INIT(column, 3, x), \
  PICK_ROW_INIT(column, 4, x), PICK_ROW_INIT(column, 5, x), PICK_ROW_INIT(column, 6, x), \
  { 1,  0, 0, 0, pick_arrow_clicked, NULL, NULL, PICK_BUTTON(column, 0), (x) + 187, 52, (x) + 187, 52, 22, 24, \
    gui_area_new_normal_button, 278, GUIStr_Empty, 0, {0}, 0, pick_arrow_maintain }, \
  { 1,  0, 0, 0, pick_arrow_clicked, NULL, NULL, PICK_BUTTON(column, 1), (x) + 187, 194, (x) + 187, 194, 22, 24, \
    gui_area_new_normal_button, 280, GUIStr_Empty, 0, {0}, 0, pick_arrow_maintain }

// The areas must not overlap: which of two overlapping buttons gets the mouse depends on free button slots.
struct GuiButtonInit soul_transfer_pick_buttons[] = {
  { 0,  0, 0, 0, NULL,                 NULL, NULL, 0,  10,  12,  10,  12, 432,  36, draw_pick_header, 0, GUIStr_Empty, 0, {0}, 0, NULL },
  PICK_COLUMN_INIT(PickCol_Vessel, 12),
  PICK_COLUMN_INIT(PickCol_Sacrifice, 231),
  { 0,  0, 0, 0, NULL,                 NULL, NULL, 0,  10, 224,  10, 224, 432,  36, draw_pick_footer, 0, GUIStr_Empty, 0, {0}, 0, NULL },
  // same sprites and offsets as the Keeper's popup
  { 0,  0, 0, 1, pick_cancel_clicked,  NULL, NULL, 0, 156, 236, 158, 268,  46,  28, draw_soul_transfer_answer_button, 46, GUIStr_Empty, 0, {0}, 0, NULL },
  { 0,  0, 0, 1, pick_confirm_clicked, NULL, NULL, 0, 250, 236, 252, 268,  46,  28, draw_soul_transfer_answer_button, 48, GUIStr_Empty, 0, {0}, 0, pick_confirm_maintain },
  {-1,  0, 0, 0, NULL,                 NULL, NULL, 0,   0,   0,   0,   0,   0,   0, NULL,             0, 0,            0, {0}, 0, NULL },
};

struct GuiMenu soul_transfer_pick_menu =
 { GMnu_SOUL_TRANSFER_PICK, 0, 4, soul_transfer_pick_buttons, POS_GAMECTR, POS_GAMECTR, 452, 306, gui_pretty_background, 0, NULL, NULL, 0, 1, 0,};

/** Sends a confirmed pair once the packet's action slot is free. */
static void send_pending_request(PlayerNumber plyr_idx, const struct SoulTransfer *st)
{
    if (!pick_request_pending) {
        return;
    }
    const struct Thing *target = selected_creature(PickCol_Vessel, plyr_idx);
    const struct Thing *sacrifice = selected_creature(PickCol_Sacrifice, plyr_idx);
    if ((st->phase != SoulTr_Ready) || (target == NULL) || (sacrifice == NULL)) {
        pick_request_pending = false;
        return;
    }
    struct PlayerInfo *player = get_my_player();
    if (get_players_packet_action(player) == PckA_None) {
        set_players_packet_action(player, PckA_SoulTransferRequest, target->index, sacrifice->index, 0, 0);
        pick_request_pending = false;
    }
}

/** Local input of the Archon each frame: opens or closes the chooser, keeps its lists current, sends its request.
 * @return True if a key was used. */
TbBool soul_transfer_archon_inputs(void)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const struct UserState *ustate = local_team_user(&plyr_idx, &st);
    const TbBool may_pick = (ustate != NULL) && (ustate->role == UsrRole_Archon) && (ustate->view_type == PVT_DungeonTop)
        && (ustate->controlled_thing_idx == 0) && (ustate->instance_num != PI_DirctCtrl)
        && ((st->phase == SoulTr_Cooldown) || (st->phase == SoulTr_Ready));
    if (!may_pick) {
        pick_request_pending = false;
        if (menu_is_active(GMnu_SOUL_TRANSFER_PICK)) {
            turn_off_menu(GMnu_SOUL_TRANSFER_PICK);
        }
        return false;
    }
    send_pending_request(plyr_idx, st);
    TbBool key_used = false;
    if (!local_user_is_typing() && is_key_pressed(KC_Y, KMod_NONE)) {
        clear_key_pressed(KC_Y);
        key_used = true;
        if (menu_is_active(GMnu_SOUL_TRANSFER_PICK)) {
            turn_off_menu(GMnu_SOUL_TRANSFER_PICK);
        } else if (!pick_request_pending) {
            memset(pick_columns, 0, sizeof(pick_columns));
            pick_seen_target = 0;
            turn_on_menu(GMnu_SOUL_TRANSFER_PICK);
        }
    }
    if (!menu_is_active(GMnu_SOUL_TRANSFER_PICK)) {
        return key_used;
    }
    if (st->target_idx != pick_seen_target) {
        // picked on the map, before or while the chooser is open
        pick_seen_target = st->target_idx;
        const struct Thing *target = pair_creature(st->target_idx, st->target_creation, plyr_idx);
        if (target != NULL) {
            select_creature(PickCol_Vessel, target);
        }
    }
    if (wheel_scrolled_up || wheel_scrolled_down) {
        const struct GuiMenu *gmnu = get_active_menu(menu_id_to_number(GMnu_SOUL_TRANSFER_PICK));
        const TbBool left = GetMouseX() < gmnu->pos_x + gmnu->width / 2;
        pick_columns[left ? PickCol_Vessel : PickCol_Sacrifice].scroll += wheel_scrolled_up ? -1 : 1;
    }
    update_pick_lists(plyr_idx);
    return key_used;
}

/** The icon for the thought cloud of a creature in the local team's soul transfer, or NULL.
 * Only the team's Archon and Keeper see it.
 */
const struct TbSprite *soul_transfer_marker_sprite(const struct Thing *thing)
{
    PlayerNumber plyr_idx;
    const struct SoulTransfer *st;
    const struct UserState *ustate = local_team_user(&plyr_idx, &st);
    if ((ustate == NULL) || (thing->owner != plyr_idx)) {
        return NULL;
    }
    const TbBool pending = (st->phase == SoulTr_AwaitKeeper);
    const TbBool picking = (st->phase == SoulTr_Ready) && (ustate->role == UsrRole_Archon);
    if (!pending && !picking) {
        return NULL;
    }
    if ((thing->index == st->target_idx) && (thing->creation_turn == st->target_creation)) {
        return get_panel_sprite(get_power_model_stats(PwrK_POSSESS)->medsym_sprite_idx);
    }
    if (pending && (thing->index == st->sacrifice_idx) && (thing->creation_turn == st->sacrifice_creation)) {
        return get_panel_sprite(get_room_kind_stats(RoK_TEMPLE)->medsym_sprite_idx);
    }
    return NULL;
}

/******************************************************************************/
// The spectacle: what all players see and hear of titans and their single combat.

static char banner_text[SOUL_TRANSFER_HUD_LINE_LEN];
static GameTurn banner_start_turn = 0;
static GameTurn banner_until_turn = 0;

/** Shows a large flashing message in the middle of everyone's screen, with a sound. */
static void show_banner(int seconds, const char *fmt_str, ...)
{
    va_list val;
    va_start(val, fmt_str);
    vsnprintf(banner_text, sizeof(banner_text), fmt_str, val);
    va_end(val);
    banner_start_turn = get_gameturn();
    banner_until_turn = banner_start_turn + seconds * turns_per_second;
    play_non_3d_sample(snd_spell_armageddon);
}

/** The name of the user playing a team's Keeper, never empty. */
static const char *team_keeper_name(PlayerNumber plyr_idx)
{
    const char *name = network_user_name(seat_user_with_role(plyr_idx, UsrRole_Keeper));
    return ((name != NULL) && (name[0] != '\0')) ? name : "Unknown";
}

void soul_titan_announce(PlayerNumber plyr_idx)
{
    show_banner(BANNER_SECONDS, "Keeper '%s' has summoned a terrifying power", team_keeper_name(plyr_idx));
}

void soul_duel_announce_start(void)
{
    show_banner(BANNER_SECONDS_FIGHT, "SINGLE COMBAT!");
}

/** @param winner The winning team, or -1 for a draw. */
void soul_duel_announce_end(PlayerNumber winner)
{
    if (winner >= 0) {
        show_banner(BANNER_SECONDS, "The titan of Keeper '%s' is victorious!", team_keeper_name(winner));
    } else {
        show_banner(BANNER_SECONDS, "The titans part. Nobody has won.");
    }
}

/** Plays the battle music during single combat and returns to the level's music afterwards.
 * game.music_track and game.music_fname keep naming the level's music, so that's what a saved game resumes. */
void soul_duel_update_music(TbBool any_duel)
{
    static TbBool playing = false;
    static TbBool unavailable = false;
    if ((!any_duel && !playing) || ((features_enabled & Ft_NoCdMusic) == 0)) {
        return;
    }
    if (!any_duel) {
        playing = false;
        if ((game.music_track < 0) && (game.music_fname[0] != '\0')) {
            play_music(game.music_fname);
        } else {
            play_music_track(max(0, (int)game.music_track));
        }
        return;
    }
    if (unavailable) {
        return;
    }
    // called every turn, because loading or resyncing a game restarts the level's music; it does nothing if already playing
    const char *path = prepare_file_path(FGrp_FxData, DUEL_MUSIC_FILE);
    if (!playing && !LbFileExists(path)) {
        WARNLOG("No battle music: %s is missing", path);
        unavailable = true;
        return;
    }
    const int8_t level_track = game.music_track;
    char level_fname[sizeof(game.music_fname)];
    memcpy(level_fname, game.music_fname, sizeof(level_fname));
    playing = true;
    unavailable = !play_music(path);
    game.music_track = level_track;
    memcpy(game.music_fname, level_fname, sizeof(level_fname));
}

static void draw_banner(void)
{
    const GameTurn now = get_gameturn();
    if ((now >= banner_until_turn) || (now < banner_start_turn)) {
        return; // over, or left from an earlier game
    }
    LbTextSetFont(winfont);
    const long view_x = local_state.engine_window_x;
    const long view_w = local_state.engine_window_width;
    int tx_units_per_px = BANNER_TEXT_SCALE * font_size_units_per_px(chat_font_size);
    tx_units_per_px = max(4, min(tx_units_per_px, (int)(view_w * 15 / max(1L, (long)LbTextStringWidth(banner_text)))));
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    const long y = MyScreenHeight / 4;
    const TbBool bright = ((now - banner_start_turn) / BANNER_FLASH_TURNS) % 2 == 0;
    const TbPixel colour = bright ? COLOUR_BANNER_BRIGHT : COLOUR_BANNER_DARK;
    const long edge = max(1L, line_h / 12);
    RendererSetDrawFlags(0);
    LbDrawBox(view_x, y - line_h / 2, view_w, 2 * line_h, colour);
    LbDrawBox(view_x, y - line_h / 2 + edge, view_w, 2 * line_h - 2 * edge, COLOUR_BANNER_BOX);
    draw_text_line(view_x, y, view_w, tx_units_per_px, Lb_TEXT_HALIGN_CENTER | Lb_TEXT_ONE_COLOR, colour, banner_text);
    LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
}

/** One side of the single combat display: the Keeper's name, the titan, and its health.
 * @param mirrored The bar empties towards the right instead of the left. */
static void draw_duel_side(PlayerNumber plyr_idx, long x, long y, long w, int tx_units_per_px, TbBool mirrored)
{
    const struct Thing *titan = get_team_titan(plyr_idx);
    if (thing_is_invalid(titan)) {
        return;
    }
    char name[64];
    char text[SOUL_TRANSFER_HUD_LINE_LEN];
    creature_short_name(titan, name, sizeof(name));
    snprintf(text, sizeof(text), "%s: %s", team_keeper_name(plyr_idx), name);
    const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
    draw_text_line(x, y, w, tx_units_per_px, mirrored ? Lb_TEXT_HALIGN_RIGHT : Lb_TEXT_HALIGN_LEFT, 0, text);
    const long max_health = max(1L, (long)creature_control_get_from_thing(titan)->max_health);
    const long fill = (long)((int64_t)w * clamp((long)titan->health, 0L, max_health) / max_health);
    const long t = max(1L, line_h / 8);
    LbDrawBox(x - t, y + line_h, w + 2 * t, line_h * 3 / 4 + 2 * t, COLOUR_BUTTON_FRAME);
    LbDrawBox(x, y + line_h + t, w, line_h * 3 / 4, COLOUR_COUNTDOWN_EMPTY);
    if (fill > 0) {
        LbDrawBox(mirrored ? (x + w - fill) : x, y + line_h + t, fill, line_h * 3 / 4, COLOUR_COUNTDOWN);
    }
}

/** The single combat display along the top: both titans' health with the time left between them. */
static void draw_duel_bars(void)
{
    for (PlayerNumber plyr_idx = 0; plyr_idx < PLAYERS_COUNT; plyr_idx++)
    {
        const struct SoulTransfer *st = get_team_soul_transfer(plyr_idx);
        if ((st == NULL) || (st->duel_rival == 0)) {
            continue;
        }
        LbTextSetFont(winfont);
        const int tx_units_per_px = font_size_units_per_px(chat_font_size);
        const long view_x = local_state.engine_window_x;
        const long view_w = local_state.engine_window_width;
        const long margin = view_w / 16;
        const long middle_w = view_w / 8;
        const long side_w = (view_w - 2 * margin - middle_w) / 2;
        const long y = MyScreenHeight / 100;
        const long line_h = LbTextLineHeight() * tx_units_per_px / 16;
        char text[SOUL_TRANSFER_HUD_LINE_LEN];
        const int seconds = seconds_left(st->duel_deadline);
        snprintf(text, sizeof(text), "%d:%02d", seconds / 60, seconds % 60);
        RendererSetDrawFlags(0);
        draw_duel_side(plyr_idx, view_x + margin, y, side_w, tx_units_per_px, false);
        draw_duel_side(st->duel_rival - 1, view_x + margin + side_w + middle_w, y, side_w, tx_units_per_px, true);
        draw_text_line(view_x + margin + side_w, y, middle_w, tx_units_per_px, Lb_TEXT_HALIGN_CENTER, 0, "VS");
        draw_text_line(view_x + margin + side_w, y + line_h, middle_w, tx_units_per_px, Lb_TEXT_HALIGN_CENTER, 0, text);
        LbTextSetWindow(0, 0, MyScreenWidth, MyScreenHeight);
        return; // one at a time: a third and fourth titan are too rare to draw twice
    }
}

/** Draws what all players see, whatever their team. */
void draw_soul_transfer_spectacle(void)
{
    draw_duel_bars();
    draw_banner();
}

/** The pulsing glow of a creature an Archon is inside: gold for a free imp, blood red after a soul transfer.
 * @return False if the creature doesn't glow.
 */
TbBool soul_vessel_glow(const struct Thing *thing, TbPixel *colour)
{
    const TbPixel imp_pulse[GLOW_PULSE_STEPS] = {
        COLOUR_IMP_GLOW_DIM, COLOUR_IMP_GLOW_MID, COLOUR_IMP_GLOW_BRIGHT, COLOUR_IMP_GLOW_MID};
    const TbPixel vessel_pulse[GLOW_PULSE_STEPS] = {
        COLOUR_VESSEL_GLOW_DIM, COLOUR_VESSEL_GLOW_MID, COLOUR_VESSEL_GLOW_BRIGHT, COLOUR_VESSEL_GLOW_MID};
    const int step = (get_gameturn() / GLOW_STEP_TURNS) % GLOW_PULSE_STEPS;
    switch (get_soul_vessel_kind(thing))
    {
    case SoulVsl_Imp:
        *colour = imp_pulse[step];
        return true;
    case SoulVsl_Transfer:
    case SoulVsl_Titan:
        *colour = vessel_pulse[step];
        return true;
    default:
        return false;
    }
}

/******************************************************************************/
#ifdef __cplusplus
}
#endif
