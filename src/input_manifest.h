/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md */
#ifndef MADEIRA_DOCK_INPUT_MANIFEST_H
#define MADEIRA_DOCK_INPUT_MANIFEST_H
#include <stdbool.h>
#include <stddef.h>

/* dock-steam-input: a game's Steam Input action manifest (KeyValues text, root
 * "In Game Actions") names a default layout file per controller type:
 *   "configurations" { "controller_xbox360" { "0" { "path" "xbox_360_mapping.vdf" } } }
 * Writes the first "path" under configurations/<type> into out (NUL-terminated).
 * False when there is none, it does not fit, or it is not a plain relative path
 * (empty, absolute, a drive, or a ".." part): Dock only reads beside the manifest. */
bool sh_input_manifest_path(const char *text, size_t length, const char *type, char *out, size_t capacity);
#endif
