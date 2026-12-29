/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md
 * dock-steam-input: the layout path in a Steam Input action manifest. Bounded,
 * no allocation; malformed text gives false. */
#include "input_manifest.h"
#include <string.h>

#define SH_KV_TOKEN 256
#define SH_KV_DEPTH 16

enum token_kind { TOKEN_END, TOKEN_OPEN, TOKEN_CLOSE, TOKEN_TEXT, TOKEN_BAD };

struct cursor { const char *p, *end; };

static enum token_kind next_token(struct cursor *c, char *text, size_t *text_length)
{
    for (;;) {
        while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
        if (c->p + 1 < c->end && c->p[0] == '/' && c->p[1] == '/') {
            while (c->p < c->end && *c->p != '\n') c->p++;
            continue;
        }
        break;
    }
    if (c->p >= c->end || !*c->p) return TOKEN_END;
    if (*c->p == '{') { c->p++; return TOKEN_OPEN; }
    if (*c->p == '}') { c->p++; return TOKEN_CLOSE; }
    size_t n = 0;
    if (*c->p == '"') {
        c->p++;
        while (c->p < c->end && *c->p != '"') {
            char ch = *c->p++;
            if (ch == '\\' && c->p < c->end) {
                ch = *c->p++;
                if (ch == 'n') ch = '\n'; else if (ch == 't') ch = '\t';
            }
            if (n + 1 >= SH_KV_TOKEN) return TOKEN_BAD;
            text[n++] = ch;
        }
        if (c->p >= c->end) return TOKEN_BAD;
        c->p++;
    } else {
        while (c->p < c->end && *c->p && *c->p != ' ' && *c->p != '\t' && *c->p != '\r' &&
               *c->p != '\n' && *c->p != '{' && *c->p != '}' && *c->p != '"') {
            if (n + 1 >= SH_KV_TOKEN) return TOKEN_BAD;
            text[n++] = *c->p++;
        }
    }
    text[n] = 0;
    *text_length = n;
    return TOKEN_TEXT;
}

static bool same(const char *a, const char *b)
{
    for (; *a && *b; ++a, ++b) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return false;
    }
    return !*a && !*b;
}

static bool plain_relative(const char *path)
{
    if (!path[0] || path[0] == '/' || path[0] == '\\' || strchr(path, ':')) return false;
    const char *part = path;
    for (const char *q = path;; ++q) {
        if (*q == '/' || *q == '\\' || !*q) {
            if (q - part == 2 && part[0] == '.' && part[1] == '.') return false;
            if (!*q) break;
            part = q + 1;
        }
    }
    return true;
}

bool sh_input_manifest_path(const char *text, size_t length, const char *type, char *out, size_t capacity)
{
    if (!text || !type || !out || !capacity) return false;
    out[0] = 0;
    struct cursor c = { text, text + length };
    char keys[SH_KV_DEPTH][SH_KV_TOKEN];
    char key[SH_KV_TOKEN], value[SH_KV_TOKEN];
    size_t key_length = 0, value_length = 0;
    int depth = 0;
    for (;;) {
        enum token_kind kind = next_token(&c, key, &key_length);
        if (kind == TOKEN_END) return false;
        if (kind == TOKEN_BAD || kind == TOKEN_OPEN) return false;
        if (kind == TOKEN_CLOSE) {
            if (--depth < 0) return false;
            continue;
        }
        if (key_length && key[0] == '[') continue;   /* a conditional after a value */
        /* A conditional such as [$WIN32] after a key or value is skipped. */
        kind = next_token(&c, value, &value_length);
        while (kind == TOKEN_TEXT && value_length && value[0] == '[') kind = next_token(&c, value, &value_length);
        if (kind == TOKEN_OPEN) {
            if (depth >= SH_KV_DEPTH) return false;
            memcpy(keys[depth], key, key_length + 1);
            depth++;
            continue;
        }
        if (kind != TOKEN_TEXT) return false;
        if (depth == 4 && same(keys[1], "configurations") && same(keys[2], type) && same(key, "path")) {
            if (value_length + 1 > capacity || !plain_relative(value)) return false;
            memcpy(out, value, value_length + 1);
            return true;
        }
    }
}
