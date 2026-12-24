/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 camhawk
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md */
#ifndef MADEIRA_STEAM_HOST_WEBHELPER_H
#define MADEIRA_STEAM_HOST_WEBHELPER_H
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include "probe.h"
/* dock-web-helper: Valve's web helper for a game that needs ISteamHTMLSurface.
 * The game's own copy of steamclient opens the shared section
 * "SteamChrome_MasterStream_spid<ActiveProcess pid>_mem-IPCWrapper"; only
 * steamwebhelper.exe creates it, and only steam.exe starts that program. Dock
 * has no steam.exe, so ISteamHTMLSurface::Init fails and a game that insists on
 * it (Company of Heroes 2) quits. Here Dock starts Valve's own, unmodified
 * steamwebhelper.exe as steam.exe does, with its own process id as -steampid.
 * On only with MADEIRA_DOCK_WEB_HELPER=1; 0 or unset starts nothing.
 * A helper that is missing, fails or is late never stops the game's launch.
 */
#define SH_WEB_HELPER_WAIT_MS 45000ULL
struct sh_web_helper { HANDLE process; uint32_t pid; };
bool sh_web_helper_wanted(void);
/* client: the module steamclient64.dll was loaded as, for -steampath. The helper is taken from
 * the folder Madeira downloads it to, else from Steam Big Picture's. */
bool sh_web_helper_start(struct sh_web_helper *helper, HMODULE client, const struct sh_observer *o);
/* The stream exists: the helper serves this host's process id. */
bool sh_web_helper_ready(void);
/* False once the helper ended by itself; *code is then its exit code. */
bool sh_web_helper_alive(const struct sh_web_helper *helper, int32_t *code);
void sh_web_helper_end(struct sh_web_helper *helper, const struct sh_observer *o);
#endif
