/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md */
#include "input_manifest.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static bool find(const char *text, const char *type, char *out, size_t cap)
{
    return sh_input_manifest_path(text, strlen(text), type, out, cap);
}
int main(void)
{
    /* The shape of Deadlock's steam_input_manifest.vdf. */
    const char *manifest =
        "\"In Game Actions\"\n{\n\t\"major_revision\"\t\t\"3\"\n\t\"configurations\"\n\t{\n"
        "\t\t\"controller_ps5\"\n\t\t{\n\t\t\t\"0\" { \"path\" \"ps5_controller_mapping_gyro.vdf\" }\n"
        "\t\t\t\"2\" { \"path\" \"ps5_controller_mapping.vdf\" }\n\t\t}\n"
        "\t\t\"controller_xbox360\"\n\t\t{\n\t\t\t\"0\"\n\t\t\t{\n\t\t\t\t\"path\" \"xbox_360_mapping.vdf\"\n\t\t\t}\n\t\t}\n"
        "\t\t\"controller_xboxone\" { \"0\" { \"path\" \"xbox_one_mapping.vdf\" } }\n\t}\n"
        "\t\"actions\" { \"GameControls\" { \"title\" \"#InGame_Controls\" \"Button\" { \"path\" \"not this\" } } }\n}\n";
    char out[64];
    assert(find(manifest, "controller_xbox360", out, sizeof out) && !strcmp(out, "xbox_360_mapping.vdf"));
    assert(find(manifest, "CONTROLLER_XBOXONE", out, sizeof out) && !strcmp(out, "xbox_one_mapping.vdf"));
    assert(find(manifest, "controller_ps5", out, sizeof out) && !strcmp(out, "ps5_controller_mapping_gyro.vdf"));
    assert(!find(manifest, "controller_switch_pro", out, sizeof out) && !out[0]);
    assert(!find(manifest, "Button", out, sizeof out));
    assert(!find(manifest, "controller_xbox360", out, 8));           /* does not fit */
    /* Comments, bare words and conditionals. */
    assert(find("// c\nroot { configurations { controller_xbox360 [$WIN32] { 0 { path a/b.vdf [$WIN32] } } } }",
                "controller_xbox360", out, sizeof out) && !strcmp(out, "a/b.vdf"));
    /* Only plain relative paths. */
    const char *bad[] = {"../x.vdf", "a/../x.vdf", "C:\\x.vdf", "/x.vdf", "\\\\server\\x.vdf", ""};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        char text[160];
        snprintf(text, sizeof text, "r { configurations { t { 0 { \"path\" \"%s\" } } } }", bad[i]);
        assert(!find(text, "t", out, sizeof out));
    }
    assert(find("r { configurations { t { 0 { path ..x.vdf } } } }", "t", out, sizeof out));
    /* Malformed or truncated text, and stray closes. */
    const char *broken[] = {"r { configurations { t { 0 { \"path\" \"x.vdf", "r { \"unterminated", "}", "{ }", "r { { } }", ""};
    for (unsigned i = 0; i < sizeof broken / sizeof broken[0]; ++i) assert(!find(broken[i], "t", out, sizeof out));
    char deep[2048] = "r";
    for (int i = 0; i < 40; ++i) strcat(deep, " k {");
    assert(!find(deep, "t", out, sizeof out));
    char longkey[600]; memset(longkey, 'a', 599); longkey[599] = 0;
    assert(!find(longkey, "t", out, sizeof out));
    assert(!sh_input_manifest_path(NULL, 0, "t", out, sizeof out) && !sh_input_manifest_path(manifest, strlen(manifest), "t", out, 0));
    /* Length bounds the read: the xbox entry is past the cut. */
    assert(!sh_input_manifest_path(manifest, 60, "controller_xbox360", out, sizeof out));
    puts("PASS: action manifest layout paths, case, comments, conditionals, relative-path and malformed-text rejection");
    return 0;
}
