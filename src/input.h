/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md */
#ifndef MADEIRA_DOCK_INPUT_H
#define MADEIRA_DOCK_INPUT_H
#include "session.h"

/* dock-steam-input: a test of Steam Input layout loading. Desktop Steam's
 * SteamUI gives the controller engine a game's layout (IClientControllerSerialized
 * LoadConfigFromVDFString, then ActivateConfig); Dock runs no SteamUI, so Steam
 * Input games such as Deadlock get no layout.
 *
 * Off unless MADEIRA_DOCK_INPUT_ACTIVATE is 1 (ActivateConfig's flag false) or 2
 * (true). When on, Dock looks in the game's install folder for the game's own
 * action manifest (steam_input_manifest.vdf, at most 6 folders deep), takes the
 * layout file it names for MADEIRA_DOCK_INPUT_TYPE (default controller_xbox360,
 * then controller_xboxone), and once the game runs, 3, 10 and 30 s in, loads that
 * layout for controller 0 and activates it. No manifest or layout: it only
 * activates, as the first test did. Unpinned build or method mismatch: it reports
 * input-activate-available=0 and calls nothing. The launch is never affected.
 * Reports numbers only, never paths.
 *
 * MADEIRA_DOCK_INPUT_OVERLAY=1 (independent of the above): Deadlock starts Steam
 * Input only when ISteamUtils::IsOverlayEnabled() is true, which Valve's client reads
 * from a byte flag in the GameOverlayRenderer64.dll steam_api loads into the game; the
 * overlay sets it only after hooking presents, never under Madeira. For 180 s after
 * the game runs, Dock finds that module in each process under the install folder,
 * decodes the flag from the IsOverlayEnabled export's code and sets it (input.c). */
struct sh_input {
    void *controller;
    const struct dock_client_layout *layout;
    const struct sh_observer *o;
    uint32_t appid;
    bool flag;
    unsigned done;
    uint64_t running_ms;
    char *vdf;               /* the layout text, or NULL */
    /* overlay stand-in */
    bool overlay;
    wchar_t *install_dir;    /* copy, for matching game processes */
    uint64_t overlay_polled_ms;
    uint32_t overlay_pids[16];
    unsigned overlay_count;
};

/* install_dir: the game's verified install folder, or NULL. */
void sh_input_init(struct sh_input *in, HMODULE module, void *engine, int32_t pipe, uint32_t appid,
                   const wchar_t *install_dir, const struct dock_client_layout *layout,
                   const struct sh_observer *o);
/* Call from the launch loop. */
void sh_input_poll(struct sh_input *in, bool game_running);
void sh_input_end(struct sh_input *in);
#endif
