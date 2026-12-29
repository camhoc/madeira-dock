/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md
 * ml1820: launch through Valve's real app manager after authenticated
 * entitlement checks. The installed game, API DLLs and DRM remain unchanged.
 */
#include "launch.h"
#include "friends.h"
#include "input.h"
#include "hold.h"
#include "scm.h"
#include "validation.h"
#include "webhelper.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ml1970: an interrupted or stalled client update eventually fails closed. */
#define SH_CONTENT_WAIT_MS (6ULL * 60 * 60 * 1000)
#define SH_CONFIG_WAIT_MS (2ULL * 60 * 1000)   /* ml2011 */
#define SH_CONFIG_RETRY_MS 5000
#define SH_SESSION_WAIT_MS (3ULL * 60 * 1000)  /* ml2015 */
#define SH_SESSION_RETRY_MS 15000

#ifdef _WIN64
typedef void *(__thiscall *get_manager_fn)(void *, int32_t, int32_t);
typedef int32_t (__thiscall *install_dir_fn)(void *, uint32_t, char *, int32_t);
typedef uint64_t (__thiscall *launch_fn)(void *, const uint64_t *, uint32_t, int32_t, const char *);
typedef bool (__thiscall *running_fn)(void *, const uint64_t *);
typedef bool (__thiscall *call_result_fn)(void *, int32_t, uint64_t, void *, int32_t, int32_t, bool *);

static bool method_is(HMODULE module, void *object, unsigned slot, uintptr_t rva)
{
    return dock_method_is((uintptr_t)module, object, slot, rva);
}

struct saved_value { HKEY key; const wchar_t *name; DWORD previous, written; bool existed, changed; };
/* [dock-code42-log] Why publish() refused, for the log only: what (1 the
 * query failed, 2 an existing value is not a 4-byte DWORD, 3 the write
 * failed), the registry status, and the existing value's type and size.
 */
static struct { int32_t what, status, type, size; } publish_fail;
/* [dock-registry-create] Open-or-create for the two Steam discovery keys.
 * Off switch: env MADEIRA_DOCK_REGISTRY_CREATE=0 (in the game's own config as
 * env.MADEIRA_DOCK_REGISTRY_CREATE = 0) keeps the old behaviour (open only).
 * Steps: open; on any failure wait 1 s and open once more (an open changes
 * nothing); if the key is still missing (ERROR_FILE_NOT_FOUND/PATH_NOT_FOUND)
 * create it (RegCreateKeyExW, same access) and report it.
 */
static bool registry_create_enabled(void)
{
    wchar_t v[8];
    DWORD n = GetEnvironmentVariableW(L"MADEIRA_DOCK_REGISTRY_CREATE", v, 8);
    return !(n == 1 && v[0] == L'0');
}
static LSTATUS open_or_create(HKEY root, const wchar_t *path, REGSAM extra, HKEY *out, int32_t *created)
{
    REGSAM sam = KEY_QUERY_VALUE | KEY_SET_VALUE | extra;
    LSTATUS s = RegOpenKeyExW(root, path, 0, sam, out);
    if (s == ERROR_SUCCESS || !registry_create_enabled()) return s;
    Sleep(1000);
    s = RegOpenKeyExW(root, path, 0, sam, out);
    if (s != ERROR_FILE_NOT_FOUND && s != ERROR_PATH_NOT_FOUND) return s;
    DWORD disp = 0;
    s = RegCreateKeyExW(root, path, 0, NULL, 0, sam, NULL, out, &disp);
    if (s == ERROR_SUCCESS && disp == REG_CREATED_NEW_KEY) *created += 1;
    return s;
}
static bool publish(struct saved_value *v, DWORD value)
{
    memset(&publish_fail, 0, sizeof(publish_fail));
    DWORD type = 0, size = sizeof(DWORD);
    LSTATUS status = RegQueryValueExW(v->key, v->name, NULL, &type, (BYTE *)&v->previous, &size);
    v->existed = status == ERROR_SUCCESS;
    if ((v->existed && (type != REG_DWORD || size != sizeof(DWORD))) ||
        (!v->existed && status != ERROR_FILE_NOT_FOUND)) {
        publish_fail.what = v->existed ? 2 : 1;
        publish_fail.status = (int32_t)status;
        publish_fail.type = (int32_t)type;
        publish_fail.size = (int32_t)size;
        return false;
    }
    v->written = value;
    status = RegSetValueExW(v->key, v->name, 0, REG_DWORD, (BYTE *)&value, sizeof(value));
    if (status != ERROR_SUCCESS) {
        publish_fail.what = 3;
        publish_fail.status = (int32_t)status;
        return false;
    }
    v->changed = true;
    return true;
}

static bool restore(struct saved_value *v)
{
    if (!v->changed) return true;
    DWORD current = 0, size = sizeof(current), type = 0;
    if (RegQueryValueExW(v->key, v->name, NULL, &type, (BYTE *)&current, &size) != ERROR_SUCCESS ||
        type != REG_DWORD || current != v->written) return false;
    LSTATUS status = v->existed ?
        RegSetValueExW(v->key, v->name, 0, REG_DWORD, (BYTE *)&v->previous, sizeof(DWORD)) :
        RegDeleteValueW(v->key, v->name);
    return status == ERROR_SUCCESS;
}

/* dock-steam-readback (ported from BCD 0.1.1023 tools/patch-dock-steam-readback.py, Copyright 2026 thebcd69 (BCD), GPL-3.0-only, see LICENSE-BCD.md; modified for Madeira 2026-12-21: the report lines are opt-in).
 * A trace, on only with MADEIRA_DOCK_READBACK=1. The three values publish() wrote, read back: bit 0 pid, bit 1 ActiveUser, bit 2 SteamPID equal to what was written, bit 3 a read failed. */
static int32_t dock_readback(const struct saved_value *values)
{
    int32_t mask = 0;
    for (int i = 0; i < 3; ++i) {
        DWORD current = 0, size = sizeof(current), type = 0;
        if (!values[i].key ||
            RegQueryValueExW(values[i].key, values[i].name, NULL, &type, (BYTE *)&current, &size) != ERROR_SUCCESS ||
            type != REG_DWORD)
            mask |= 8;
        else if (current == values[i].written) mask |= 1 << i;
    }
    return mask;
}

/* env.MADEIRA_DOCK_REASSERT = 1: a published value found changed is written again; returns the writes. */
static int32_t dock_reassert(struct saved_value *values)
{
    int32_t writes = 0;
    for (int i = 0; i < 3; ++i) {
        DWORD current = 0, size = sizeof(current), type = 0;
        if (!values[i].changed) continue;
        if (RegQueryValueExW(values[i].key, values[i].name, NULL, &type, (BYTE *)&current, &size) == ERROR_SUCCESS &&
            type == REG_DWORD && current == values[i].written) continue;
        if (RegSetValueExW(values[i].key, values[i].name, 0, REG_DWORD, (const BYTE *)&values[i].written,
                           sizeof(DWORD)) == ERROR_SUCCESS) ++writes;
    }
    return writes;
}

static bool dock_reassert_wanted(void)
{
    wchar_t text[4] = {0};
    return GetEnvironmentVariableW(L"MADEIRA_DOCK_REASSERT", text, 4) == 1 && text[0] == L'1';
}

/* env.MADEIRA_DOCK_READBACK = 1: the readback and loop-gap report lines. Off: nothing is read or reported. */
static bool dock_readback_wanted(void)
{
    wchar_t text[4] = {0};
    return GetEnvironmentVariableW(L"MADEIRA_DOCK_READBACK", text, 4) == 1 && text[0] == L'1';
}

/* env.MADEIRA_DOCK_PUMP_MS = 1..50: the wait loop's sleep for 20 s after the launch request (else 50 ms, as always). */
static uint32_t dock_sleep_ms(const struct sh_observer *o, uint64_t since)
{
    static int read;
    static uint32_t ms;
    if (!read) {
        wchar_t text[8] = {0};
        read = 1;
        if (GetEnvironmentVariableW(L"MADEIRA_DOCK_PUMP_MS", text, 8) && text[0]) {
            long v = wcstol(text, NULL, 10);
            if (v >= 1 && v <= 50) ms = (uint32_t)v;
        }
    }
    return ms && o->now_ms() - since < 20000 ? ms : 50;
}

/* dock-steam-views (ported from BCD 0.1.1023 tools/patch-dock-steam-views.py, Copyright 2026 thebcd69 (BCD), GPL-3.0-only, see LICENSE-BCD.md; modified for Madeira 2026-12-21: opt-in).
 * Valve's steam_api64.dll reads HKCU Software\Valve\Steam\ActiveProcess with KEY_WOW64_32KEY and a 32-bit game with its default view; with a
 * Software\Wow6432Node key in HKCU both reach a tree this host never wrote. Without the node the 32-bit view is the plain key: the writes below
 * repeat what is there. On only with MADEIRA_DOCK_STEAM_VIEWS=1; the probe lines also with MADEIRA_DOCK_READBACK=1. */
struct view_dword { DWORD previous; bool existed, changed; };
struct view_mirror { HKEY active32; bool recorded; struct view_dword pid, user; };
static bool view_read_dword(HKEY key, const wchar_t *name, DWORD *out)
{
    DWORD type = 0, size = sizeof(DWORD);
    return RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &size) == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(DWORD);
}
static bool view_write_dword(HKEY key, const wchar_t *name, DWORD value)
{
    return RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(DWORD)) == ERROR_SUCCESS;
}
/* a static string is copied only when the other view lacks it or names something that is not on the drive */
static bool view_copy_sz(HKEY from, HKEY to, const wchar_t *name)
{
    wchar_t src[520], dst[520];
    DWORD src_type = 0, src_size = sizeof(src) - 2, dst_type = 0, dst_size = sizeof(dst) - 2;
    memset(src, 0, sizeof(src));
    memset(dst, 0, sizeof(dst));
    if (RegQueryValueExW(from, name, NULL, &src_type, (BYTE *)src, &src_size) != ERROR_SUCCESS || src_type != REG_SZ || !src[0]) return false;
    if (RegQueryValueExW(to, name, NULL, &dst_type, (BYTE *)dst, &dst_size) == ERROR_SUCCESS && dst_type == REG_SZ &&
        (!wcscmp(src, dst) || GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES)) return false;
    return RegSetValueExW(to, name, 0, REG_SZ, (const BYTE *)src, (DWORD)((wcslen(src) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
/* Returns the launch-view-mirror mask, or -1 when the 32-bit view's ActiveProcess key does not open (GetLastError is not meaningful: see the event). */
static int32_t view_mirror_publish(struct view_mirror *m, HKEY active64, DWORD pid, DWORD user, LSTATUS *error)
{
    int32_t bits = 0;
    DWORD now = 0;
    if (!m->active32) {
        *error = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, NULL, 0,
                                 KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_32KEY, NULL, &m->active32, NULL);
        if (*error != ERROR_SUCCESS) { m->active32 = NULL; return -1; }
    }
    bits |= 1;
    if (!view_read_dword(m->active32, L"pid", &now) || now != pid) bits |= 2;
    if (!m->recorded) {
        m->recorded = true;
        m->pid.existed = view_read_dword(m->active32, L"pid", &m->pid.previous);
        m->user.existed = view_read_dword(m->active32, L"ActiveUser", &m->user.previous);
    }
    if (view_write_dword(m->active32, L"pid", pid)) { m->pid.changed = true; bits |= 4; }
    if (view_write_dword(m->active32, L"ActiveUser", user)) { m->user.changed = true; bits |= 8; }
    {   /* the static strings: only where missing or dead (the same key: nothing to do) */
        HKEY steam64 = NULL, steam32 = NULL;
        view_copy_sz(active64, m->active32, L"SteamClientDll");
        view_copy_sz(active64, m->active32, L"SteamClientDll64");
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, KEY_QUERY_VALUE, &steam64) == ERROR_SUCCESS &&
            RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_32KEY,
                            NULL, &steam32, NULL) == ERROR_SUCCESS) {
            view_copy_sz(steam64, steam32, L"SteamPath");
            view_copy_sz(steam64, steam32, L"SteamExe");
            bits |= 16;
        }
        if (steam64) RegCloseKey(steam64);
        if (steam32) RegCloseKey(steam32);
    }
    return bits;
}
/* only the two dynamic values go back; the static strings stay like the seeded ones. Runs before the 64-bit restore: with no Wow6432Node the two keys are one. */
static void view_mirror_restore(struct view_mirror *m)
{
    if (!m->active32) return;
    if (m->pid.changed) {
        if (m->pid.existed) view_write_dword(m->active32, L"pid", m->pid.previous); else RegDeleteValueW(m->active32, L"pid");
    }
    if (m->user.changed) {
        if (m->user.existed) view_write_dword(m->active32, L"ActiveUser", m->user.previous); else RegDeleteValueW(m->active32, L"ActiveUser");
    }
    RegCloseKey(m->active32);
    m->active32 = NULL;
}
/* dock-steam-views-log (Madeira, 2026-12-22), log only: whether HKCU has a Software\Wow6432Node key. Some launchers create it, and from then on
 * steam_api (32- and 64-bit) looks for ActiveProcess under it, in every game, until the key goes away. Opens the key; never creates or writes it. */
static bool view_split(void)
{
    HKEY node = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Wow6432Node", 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &node) != ERROR_SUCCESS) return false;
    RegCloseKey(node);
    return true;
}
/* dock-steam-views-auto (Madeira, 2026-12-22): without a line the mirror runs only when that key exists, where a game cannot find Steam
 * otherwise. MADEIRA_DOCK_STEAM_VIEWS=1 always runs it, =0 never. */
static bool view_mirror_wanted(void)
{
    wchar_t text[4] = {0};
    if (GetEnvironmentVariableW(L"MADEIRA_DOCK_STEAM_VIEWS", text, 4) == 1) return text[0] == L'1';
    return view_split();
}
/* The calls of steam_api64.dll (SteamAPI_GetSteamInstallPath's key read and SteamAPI_IsSteamRunning): bit 1 RegOpenKeyExW(HKCU, ActiveProcess, 0, 0x20219) ok,
 * 2 SteamClientDll64 read (REG_SZ, not empty), 4 pid read, 8 pid is host_pid, 16 OpenProcess(0x400, pid) ok, 32 the process is still active. 63: the game finds Steam. */
static int32_t dock_steamapi_probe(DWORD host_pid)
{
    int32_t bits = 0;
    HKEY key = NULL;
    DWORD type = 0, size = sizeof(DWORD), pid = 0, dll_size = 1038;
    wchar_t dll[520];
    memset(dll, 0, sizeof(dll));
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, 0x20219, &key) != ERROR_SUCCESS) return bits;
    bits |= 1;
    if (RegQueryValueExW(key, L"SteamClientDll64", NULL, &type, (BYTE *)dll, &dll_size) == ERROR_SUCCESS && type == REG_SZ && dll[0]) bits |= 2;
    if (RegQueryValueExW(key, L"pid", NULL, &type, (BYTE *)&pid, &size) == ERROR_SUCCESS) {
        bits |= 4;
        if (pid == host_pid) bits |= 8;
    }
    RegCloseKey(key);
    HANDLE process = OpenProcess(0x400, FALSE, pid);
    if (process) {
        DWORD code = 0;
        bits |= 16;
        if (GetExitCodeProcess(process, &code) && code == 259) bits |= 32;
        CloseHandle(process);
    }
    return bits;
}

static volatile LONG interrupted;
static BOOL WINAPI on_control(DWORD control)
{
    if (control != CTRL_C_EVENT && control != CTRL_BREAK_EVENT) return FALSE;
    InterlockedExchange(&interrupted, 1);
    return TRUE;
}

/* ml1990: ask Valve's client to prepare the user's licensed custom
 * executables (CEG) before LaunchApp, as desktop Steam does. Valve's client
 * reads the files to prepare from the app manifest, extracts their DRM
 * identifiers, and requests the per-user binaries from Valve with this
 * account's own licence. Dock never creates, alters or bypasses them.
 *
 * IClientUserMap slot 71 (both pinned builds): EResult(uint32 AppID,
 * bool bForce, bool bFailFastWhenBusy, uint32 *pJobsStarted). The wrapper
 * sends the pointer's value to the in-process engine, which writes the job
 * count before the call returns; it is never NULL. bForce=false keeps
 * Valve's own identifier extraction (true skips it and reports success
 * without preparing anything). bFailFastWhenBusy=false keeps Valve's own
 * server retry policy; this host bounds the total wait instead.
 */
#define SH_CEG_WAIT_MS (5ULL * 60 * 1000)
#define SH_CEG_BUSY_RETRY_MS 10000
#define SH_CEG_REMOTE_CALL_FAILED 55
#define SH_CEG_REMOTE_RETRIES 3
#define SH_CEG_REMOTE_RETRY_MS 1500
typedef int32_t (__thiscall *ceg_request_fn)(void *, uint32_t, bool, bool, uint32_t *);

static bool wide_flag(const wchar_t *name, wchar_t expected)
{
    wchar_t value[4] = {0};
    return GetEnvironmentVariableW(name, value, 4) == 1 && value[0] == expected;
}

/* dock-web-helper: starts Valve's web helper and waits, bounded, until it
 * serves this host. Valve's client keeps being served meanwhile. Whatever
 * happens the launch goes on; false only for a malformed callback.
 */
static bool web_helper_bring_up(struct sh_web_helper *helper, HMODULE module, const struct sh_api *api,
                                const struct sh_observer *o, int32_t pipe)
{
    if (!sh_web_helper_start(helper, module, o)) return true;
    uint64_t begin = o->now_ms();
    int32_t code = 0;
    while (!InterlockedCompareExchange(&interrupted, 0, 0)) {
        for (unsigned batch = 0; batch < 64; ++batch) {
            struct sh_callback cb = {0};
            if (!api->get_callback(pipe, &cb)) break;
            bool valid = cb.id > 0 && cb.size >= 0 && (!cb.size || cb.data);
            api->free_callback(pipe);
            if (!valid) return false;
        }
        if (sh_web_helper_ready()) {
            o->event("web-helper-ready-ms", (int32_t)(o->now_ms() - begin));
            return true;
        }
        if (!sh_web_helper_alive(helper, &code)) return true;   /* its exit code is reported at the end */
        if (o->now_ms() - begin >= SH_WEB_HELPER_WAIT_MS) {
            o->event("web-helper-late", 1);
            return true;
        }
        o->sleep_ms(50);
    }
    return true;
}

/* Returns 0 once every started job reported success, or at once when the
 * first request started none (already prepared), otherwise 49 (or 12 for a
 * malformed callback). Only numeric results are reported: no paths.
 */
static int prepare_custom_binaries(HMODULE module, void *client_user,
                                   const struct sh_api *api, const struct sh_observer *o,
                                   int32_t pipe, uint32_t appid,
                                   const struct dock_client_layout *layout)
{
    if (!layout->ceg_request || !method_is(module, client_user, 71, layout->ceg_request)) {
        o->event("ceg-unsupported-client", 1);
        o->event("ceg-result", -2);
        return 49;
    }
    struct sh_ceg_progress progress = {0};
    uint64_t begin = o->now_ms(), retry_at = begin;
    bool waiting = false;
    unsigned busy = 0, logged_jobs = 0, remote_retries = 0;
    int32_t logged_reply = INT32_MIN;
    while (!InterlockedCompareExchange(&interrupted, 0, 0)) {
        uint64_t now = o->now_ms();
        if (now - begin >= SH_CEG_WAIT_MS) {
            o->event("ceg-finished-jobs", (int32_t)progress.finished);
            o->event("ceg-result", -1);
            return 49;
        }
        if (!waiting && now >= retry_at) {
            uint32_t jobs = UINT32_MAX;
            int32_t status = ((ceg_request_fn)(*(void ***)client_user)[71])(
                client_user, appid, false, false, &jobs);
            enum sh_ceg_step step = sh_ceg_request_step(status, jobs, &progress);
            if (step == SH_CEG_RETRY) {
                if (busy++ == 0) o->event("ceg-request-busy", status);
                retry_at = now + SH_CEG_BUSY_RETRY_MS;
            } else {
                o->event("ceg-request-result", status);
                o->event("ceg-request", jobs == UINT32_MAX ? -1 : (int32_t)jobs);
                /* Already prepared (OK, no job started). Trusted only from a
                 * first request: after a failed job (the retry below) the
                 * files were not prepared, so no job then still fails. */
                if (step == SH_CEG_DONE && !remote_retries) {
                    o->event("ceg-already-prepared", 1);
                    o->event("ceg-result", 1);
                    return 0;
                }
                if (step != SH_CEG_WAIT) {
                    o->event("ceg-result", progress.failure);
                    return 49;
                }
                waiting = true;
            }
        }
        for (unsigned batch = 0; batch < 64; ++batch) {
            struct sh_callback cb = {0};
            if (!api->get_callback(pipe, &cb)) break;
            bool valid = cb.id > 0 && cb.size >= 0 && (!cb.size || cb.data);
            enum sh_ceg_step step = SH_CEG_WAIT;
            int32_t value = 0;
            if (valid && cb.id == SH_CEG_JOB_FINISHED &&
                sh_decode_ceg_job(cb.data, (size_t)cb.size, appid, &value)) {
                /* A finish before any accepted request cannot be counted. */
                if (waiting) step = sh_ceg_record_job(&progress, value);
                if (waiting && (value != 1 || logged_jobs++ < 8)) o->event("ceg-job-result", value);
            } else if (valid && cb.id == SH_CEG_SERVER_REPLY &&
                       sh_decode_ceg_reply(cb.data, (size_t)cb.size, appid, &value) &&
                       value != logged_reply) {
                o->event("ceg-server-result", value);
                logged_reply = value;
            }
            api->free_callback(pipe);
            if (!valid) return SH_CALLBACK_INVALID;
            if (step == SH_CEG_DONE) {
                o->event("ceg-result", 1);
                return 0;
            }
            if (step == SH_CEG_FAIL && progress.failure == SH_CEG_REMOTE_CALL_FAILED &&
                remote_retries < SH_CEG_REMOTE_RETRIES) {
                /* 55 (RemoteCallFailed): Valve's client found no running
                 * service, demand-started it and failed this request before
                 * the emulated service was up; the service may also have
                 * ended between an earlier start and the request. Its next
                 * request finds it running. */
                o->event("ceg-request-retry", ++remote_retries);
                progress = (struct sh_ceg_progress){0};
                waiting = false;
                retry_at = o->now_ms() + SH_CEG_REMOTE_RETRY_MS;
                continue;
            }
            if (step == SH_CEG_FAIL) {
                o->event("ceg-finished-jobs", (int32_t)progress.finished);
                o->event("ceg-result", progress.failure);
                return 49;
            }
        }
        o->sleep_ms(50);
    }
    o->event("ceg-result", -3);
    return 49;
}

void sh_report_text(const char *key, const char *value); /* main.c */

static void report_path(const char *key, const wchar_t *path)
{
    static char text[4096];
    if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, text, sizeof text, NULL, NULL)) return;
    for (char *c = text; *c; c++) if (*c == '\r' || *c == '\n') *c = ' ';
    sh_report_text(key, text);
}

/* The "path" lines of one of the client's libraryfolders.vdf files, as they are on
 * disk at the time of a mismatch. Read-only. */
static void report_client_libraries(const struct sh_observer *o, const wchar_t *client,
                                    const wchar_t *sub, const char *key)
{
    static wchar_t path[32768], wide[2048];
    static char line[2048];
    if (swprintf(path, 32768, L"%ls\\%ls\\libraryfolders.vdf", client, sub) < 0) return;
    FILE *file = _wfopen(path, L"rb");
    if (!file) { o->event(key, -1); return; }
    int32_t found = 0;
    while (found < 16 && fgets(line, sizeof line, file)) {
        char *at = strstr(line, "\"path\"");
        if (!at) continue;
        line[strcspn(line, "\r\n")] = 0;
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, at, -1, wide, 2048)) continue;
        sh_report_text(key, at);
        found++;
    }
    fclose(file);
    o->event(key, found);
}

/* dock-wait-library: <library>\steamapps from <library>\steamapps\common\<folder>. */
static bool steamapps_of(const wchar_t *expected, wchar_t *out)
{
    wcsncpy(out, expected, 32767);
    out[32767] = 0;
    for (int i = 0; i < 2; i++) {
        wchar_t *slash = wcsrchr(out, L'\\');
        if (!slash) return false;
        *slash = 0;
    }
    return true;
}

/* dock-wait-library: Valve's client writes `Loaded N apps from install folder
 * "<steamapps>\appmanifest_*.acf".` to logs\content_log.txt when it has read a
 * library. N from this client session's line for `steamapps`, or -1 if there is
 * none yet. A session starts at its "Loaded Steam library folders configuration"
 * line. Read-only; the last 64 KB. */
static int32_t library_loaded_count(const wchar_t *client, const wchar_t *steamapps)
{
    static wchar_t path[32768];
    static char text[65537], folder[4096];
    if (swprintf(path, 32768, L"%ls\\logs\\content_log.txt", client) < 0) return -1;
    if (!WideCharToMultiByte(CP_UTF8, 0, steamapps, -1, folder, sizeof folder - 32, NULL, NULL)) return -1;
    strcat(folder, "\\appmanifest_*.acf");
    FILE *file = _wfopen(path, L"rb");
    if (!file) return -1;
    if (fseek(file, -65536L, SEEK_END)) fseek(file, 0, SEEK_SET);
    size_t size = fread(text, 1, 65536, file);
    fclose(file);
    text[size] = 0;
    char *session = NULL;
    for (char *at = text; (at = strstr(at, "Loaded Steam library folders configuration")); at++) session = at;
    if (!session) return -1;
    int32_t count = -1;
    for (char *line = session; line && *line;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *loaded = strstr(line, "] Loaded ");
        char *quote = strstr(line, "apps from install folder \"");
        if (loaded && quote && !_strnicmp(quote + 26, folder, strlen(folder))) count = (int32_t)atoi(loaded + 9);
        line = next;
    }
    return count;
}

/* Result 41 only, log only: how many of the library's app records this process can
 * list and read, and whether the client's libraryfolders.vdf puts the app there. */
static void report_library_records(const struct sh_observer *o, const wchar_t *client,
                                   const wchar_t *steamapps, uint32_t appid)
{
    static wchar_t path[32768];
    static char data[65536];
    int32_t listed = 0, readable = 0, unopened = 0, first_error = 0;
    WIN32_FIND_DATAW found;
    if (swprintf(path, 32768, L"%ls\\appmanifest_*.acf", steamapps) < 0) return;
    HANDLE search = FindFirstFileW(path, &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            listed++;
            if (swprintf(path, 32768, L"%ls\\%ls", steamapps, found.cFileName) < 0) continue;
            HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      NULL, OPEN_EXISTING, 0, NULL);
            if (file == INVALID_HANDLE_VALUE) {
                unopened++;
                if (!first_error) first_error = (int32_t)GetLastError();
                continue;
            }
            DWORD got = 0;
            if (ReadFile(file, data, sizeof data, &got, NULL)) {
                while (got && (data[got - 1] == '\r' || data[got - 1] == '\n' || data[got - 1] == ' ' || data[got - 1] == '\t')) got--;
                if (got && data[got - 1] == '}') readable++;
            }
            CloseHandle(file);
        } while (listed < 1024 && FindNextFileW(search, &found));
        FindClose(search);
    }
    o->event("launch-library-records-listed", listed);
    o->event("launch-library-records-readable", readable);
    o->event("launch-library-records-unopened", unopened);
    if (first_error) o->event("launch-library-records-open-error", first_error);

    /* "apps" comes before "path" in a library's block; 2 = under this library, 1 = under another. */
    static char line[2048], want[4096], tag[32], doubled[8192];
    if (!client[0] || swprintf(path, 32768, L"%ls\\config\\libraryfolders.vdf", client) < 0) return;
    if (!WideCharToMultiByte(CP_UTF8, 0, steamapps, -1, want, sizeof want, NULL, NULL)) return;
    char *tail = strrchr(want, '\\');
    if (tail) *tail = 0;
    size_t n = 0;
    for (char *c = want; *c && n + 3 < sizeof doubled; c++) { doubled[n++] = *c; if (*c == '\\') doubled[n++] = '\\'; }
    doubled[n++] = '"';
    doubled[n] = 0;
    snprintf(tag, sizeof tag, "\"%u\"", (unsigned)appid);
    FILE *file = _wfopen(path, L"rb");
    if (!file) return;
    int32_t listed_under = 0;
    bool pending = false;
    while (fgets(line, sizeof line, file)) {
        char *at = line + strspn(line, " \t");
        if (!strncmp(at, tag, strlen(tag))) pending = true;
        else if (!strncmp(at, "\"path\"", 6) && pending) {
            char *value = strstr(at + 6, "\"");
            listed_under = value && !_strnicmp(value + 1, doubled, strlen(doubled)) ? 2 : listed_under ? listed_under : 1;
            pending = false;
        }
    }
    fclose(file);
    o->event("launch-library-lists-app", listed_under);
}

/* Result 41 only: what both folders are, which libraries the client's files list
 * and where this app's manifest is. Log only; the result does not change. */
static void report_install_mismatch(const struct sh_observer *o, uint32_t appid,
                                    const wchar_t *actual, const wchar_t *expected)
{
    report_path("launch-install-directory-actual-path", actual);
    report_path("launch-install-directory-expected-path", expected);
    o->event("launch-install-directory-actual-exists", GetFileAttributesW(actual) != INVALID_FILE_ATTRIBUTES);
    o->event("launch-install-directory-expected-exists", GetFileAttributesW(expected) != INVALID_FILE_ATTRIBUTES);

    static wchar_t client[32768], path[32768], steamapps[32768];
    DWORD length = GetEnvironmentVariableW(L"MADEIRA_STEAM_HOST_CLIENT_DIR", client, 32768);
    if (length && length < 32768) {
        report_client_libraries(o, client, L"config", "launch-client-library-config");
        report_client_libraries(o, client, L"steamapps", "launch-client-library-steamapps");
        if (swprintf(path, 32768, L"%ls\\steamapps\\appmanifest_%u.acf", client, (unsigned)appid) >= 0)
            o->event("launch-install-manifest-in-client", GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
    }
    /* expected is <library>\steamapps\common\<folder> */
    wcsncpy(steamapps, expected, 32767);
    for (int i = 0; i < 2; i++) {
        wchar_t *slash = wcsrchr(steamapps, L'\\');
        if (!slash) return;
        *slash = 0;
    }
    if (swprintf(path, 32768, L"%ls\\appmanifest_%u.acf", steamapps, (unsigned)appid) >= 0)
        o->event("launch-install-manifest-in-expected", GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
    report_library_records(o, length && length < 32768 ? client : L"", steamapps, appid);
}

int sh_launch(HMODULE module, void *engine, void *client_user,
              const struct sh_api *api, const struct sh_observer *o,
              int32_t pipe, int32_t user, uint64_t steamid, uint32_t appid,
              const struct dock_client_layout *layout)
{
    if (!layout || !method_is(module, engine, 43, layout->engine_manager) ||
        !method_is(module, engine, 33, layout->engine_result) ||
        !method_is(module, client_user, 67, layout->running)) return 40;
    void *manager = ((get_manager_fn)(*(void ***)engine)[43])(engine, user, pipe);
    if (!method_is(module, manager, 2, layout->launch) ||
        !method_is(module, manager, 5, layout->install_dir)) return 40;
    char option_text[16] = {0};
    uint32_t launch_option = 0;
    SetLastError(ERROR_SUCCESS);
    DWORD option_length = GetEnvironmentVariableA("MADEIRA_STEAM_HOST_LAUNCH_OPTION", option_text, sizeof(option_text));
    if ((!option_length && GetLastError() != ERROR_ENVVAR_NOT_FOUND) || option_length >= sizeof(option_text) ||
        (option_length && !sh_parse_launch_option(option_text, &launch_option))) {
        o->event("launch-option-invalid", 1);
        return 45;
    }
    o->event("launch-option-index", (int32_t)launch_option);
    // One launch's user arguments go directly to Valve's existing pszUserArgs
    // parameter, with the selected launch option unchanged on every retry.
    static wchar_t arguments_wide[SH_LAUNCH_ARGUMENTS_CAPACITY];
    static char user_arguments[SH_LAUNCH_ARGUMENTS_CAPACITY];
    user_arguments[0] = 0;
    SetLastError(ERROR_SUCCESS);
    DWORD arguments_length = GetEnvironmentVariableW(L"MADEIRA_STEAM_HOST_ARGUMENTS",
                                                     arguments_wide, SH_LAUNCH_ARGUMENTS_CAPACITY);
    if (arguments_length >= SH_LAUNCH_ARGUMENTS_CAPACITY ||
        (!arguments_length && GetLastError() != ERROR_SUCCESS && GetLastError() != ERROR_ENVVAR_NOT_FOUND)) {
        o->event("launch-user-arguments-invalid", 1);
        return 54;
    }
    if (arguments_length) {
        int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, arguments_wide, -1,
                                       user_arguments, sizeof user_arguments, NULL, NULL);
        if (!bytes || !sh_launch_arguments_valid(user_arguments, (size_t)bytes - 1)) {
            o->event("launch-user-arguments-invalid", 1);
            return 54;
        }
    }
    o->event("launch-user-arguments-bytes", (int32_t)strlen(user_arguments));
    static char actual_utf8[32768];
    static wchar_t actual[32768], expected[32768], normalized[32768];
    DWORD length = GetEnvironmentVariableW(L"MADEIRA_STEAM_HOST_EXPECTED_INSTALL", expected, 32768);
    if (!length || length >= 32768) {
        o->event("launch-expected-install-missing", (int32_t)length);
        return 41;
    }
    /* dock-install-dir-wait: on a first launch after Madeira opens, Valve's client
     * can still answer with another path while it reads its library list (cause
     * unproven: every code 41 so far was the first play after the app opened, a plain
     * retry always worked). Ask again for up to 10 s (500 ms steps) before code 41.
     * MADEIRA_DOCK_INSTALL_DIR_WAIT=0 restores the single check. */
    wchar_t wait_value[4] = {0};
    bool wait_off = GetEnvironmentVariableW(L"MADEIRA_DOCK_INSTALL_DIR_WAIT", wait_value, 4) == 1 && wait_value[0] == L'0';
    int attempts = wait_off ? 1 : 20;
    bool matched = false;
    for (int attempt = 0; attempt < attempts && !matched; attempt++) {
        if (attempt) Sleep(500);
        int32_t got = ((install_dir_fn)(*(void ***)manager)[5])(manager, appid, actual_utf8, sizeof(actual_utf8));
        if (got <= 0 || got >= (int32_t)sizeof(actual_utf8) ||
            !memchr(actual_utf8, 0, sizeof(actual_utf8)) ||
            !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, actual_utf8, -1, actual, 32768)) {
            o->event("launch-install-directory-query-failed", attempt);
            continue;
        }
        length = GetFullPathNameW(actual, 32768, normalized, NULL);
        if (length && length < 32768 && !_wcsicmp(normalized, expected)) {
            matched = true;
            if (attempt) o->event("launch-install-directory-attempts", attempt + 1);
        }
    }
    /* dock-install-dir-samefile: Valve's client can answer with another spelling of
     * the same folder (a symlinked library such as C:\External\<drive>\SteamLibrary
     * resolved to its target). Only when the text differs: open both folders and
     * accept when they are the same file (volume + index). Never accepts a different
     * folder; MADEIRA_DOCK_INSTALL_DIR_SAMEFILE=0 restores the text-only check.
     * Lengths and the first differing character are logged (numbers only). */
    if (!matched && length && length < 32768) {
        wchar_t same_value[4] = {0};
        bool same_off = GetEnvironmentVariableW(L"MADEIRA_DOCK_INSTALL_DIR_SAMEFILE", same_value, 4) == 1 && same_value[0] == L'0';
        size_t common = 0;
        while (normalized[common] && expected[common] &&
               towlower(normalized[common]) == towlower(expected[common])) common++;
        o->event("launch-install-directory-actual-len", (int32_t)wcslen(normalized));
        o->event("launch-install-directory-expected-len", (int32_t)wcslen(expected));
        o->event("launch-install-directory-common-prefix", (int32_t)common);
        if (!same_off && normalized[0]) {
            HANDLE a = CreateFileW(normalized, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
            HANDLE b = CreateFileW(expected, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
            BY_HANDLE_FILE_INFORMATION ia, ib;
            bool opened = a != INVALID_HANDLE_VALUE && b != INVALID_HANDLE_VALUE;
            o->event("launch-install-directory-samefile-open", opened ? 1 : 0);
            if (opened && GetFileInformationByHandle(a, &ia) && GetFileInformationByHandle(b, &ib) &&
                ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
                ia.nFileIndexHigh == ib.nFileIndexHigh && ia.nFileIndexLow == ib.nFileIndexLow &&
                (ia.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (ib.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                matched = true;
                o->event("launch-install-directory-samefile", 1);
            }
            if (a != INVALID_HANDLE_VALUE) CloseHandle(a);
            if (b != INVALID_HANDLE_VALUE) CloseHandle(b);
        }
    }
    /* dock-wait-library: Valve's client names a folder that does not exist while the
     * game's folder and its record do: it has not (yet) got the library that holds the
     * game (content_log.txt on the iPad: drive libraries load up to 30 s after sign-in).
     * Keep asking for up to 60 s; stop 5 s after the client says it loaded that library.
     * Never accepts another folder. On only with MADEIRA_DOCK_WAIT_LIBRARY=1 (internal
     * test builds set it); 0 turns it off. */
    if (!matched) {
        static wchar_t steamapps[32768], record[32768], client_dir[32768];
        wchar_t library_value[4] = {0};
        bool library_wait = GetEnvironmentVariableW(L"MADEIRA_DOCK_WAIT_LIBRARY", library_value, 4) == 1 && library_value[0] == L'1';
        DWORD client_length = GetEnvironmentVariableW(L"MADEIRA_STEAM_HOST_CLIENT_DIR", client_dir, 32768);
        if (library_wait && client_length && client_length < 32768 && steamapps_of(expected, steamapps) &&
            swprintf(record, 32768, L"%ls\\appmanifest_%u.acf", steamapps, (unsigned)appid) >= 0 &&
            GetFileAttributesW(record) != INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(expected) != INVALID_FILE_ATTRIBUTES &&
            (!normalized[0] || GetFileAttributesW(normalized) == INVALID_FILE_ATTRIBUTES)) {
            o->event("launch-library-wait", 1);
            uint64_t start = o->now_ms(), loaded_at = 0;
            int32_t count = -1, logged = 0;
            while (!matched && o->now_ms() - start < 60000) {
                o->sleep_ms(500);
                int32_t got = ((install_dir_fn)(*(void ***)manager)[5])(manager, appid, actual_utf8, sizeof(actual_utf8));
                if (got > 0 && got < (int32_t)sizeof(actual_utf8) && memchr(actual_utf8, 0, sizeof(actual_utf8)) &&
                    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, actual_utf8, -1, actual, 32768)) {
                    length = GetFullPathNameW(actual, 32768, normalized, NULL);
                    matched = length && length < 32768 && !_wcsicmp(normalized, expected);
                }
                int32_t seconds = (int32_t)((o->now_ms() - start) / 1000);
                if (matched) { o->event("launch-library-wait-ready", seconds); break; }
                if (count < 0) {
                    count = library_loaded_count(client_dir, steamapps);
                    if (count >= 0) { o->event("launch-library-loaded-apps", count); loaded_at = o->now_ms(); }
                } else if (o->now_ms() - loaded_at >= 5000) break;
                if (seconds / 10 > logged) { logged = seconds / 10; o->event("launch-library-wait-seconds", seconds); }
            }
            if (!matched) o->event(count < 0 ? "external-library-not-loaded" : "external-library-loaded-without-app",
                                   count < 0 ? 1 : count);
        }
    }
    if (!matched) {
        /* Path text only (a game folder, no account data), so the next report shows the mismatch.
         * The last query may have filled the whole buffer without a NUL (the memchr check above): end it. */
        actual_utf8[sizeof(actual_utf8) - 1] = 0;
        fprintf(stderr, "[dock] install-dir mismatch: steam=%s expected=%ls\n", actual_utf8, expected);
        o->event("launch-install-directory-mismatch", 1);
        report_install_mismatch(o, appid, normalized, expected);
        return 41;
    }
    o->event("launch-install-directory-verified", 1);
    /* ml2020: a game whose launcher installed a Windows service of its own
     * needs a service manager in the game session, which otherwise has none
     * (RPC 1722 at every start of that service). MADEIRA_DOCK_GAME_SCM: 0
     * never, 1 always; unset, only when the prefix's registry lists such a
     * service (an automatic Win32 service outside the Windows folder: a
     * read-only count, game-scm-services). The start is the --start-services
     * one, bounded; it never decides whether the game launches.
     */
    {
        wchar_t scm_value[4] = {0};
        DWORD scm_length = GetEnvironmentVariableW(L"MADEIRA_DOCK_GAME_SCM", scm_value, 4);
        enum sh_game_scm_mode scm_mode = sh_game_scm_mode(scm_length ? scm_value : NULL);
        int32_t foreign = 0;
        if (scm_mode == SH_GAME_SCM_AUTO) {
            foreign = sh_game_scm_foreign_services();
            o->event("game-scm-services", foreign);
        }
        if (sh_game_scm_wanted(scm_mode, foreign > 0 ? (unsigned)foreign : 0u)) {
            bool timed_out = false;
            int32_t outcome = sh_game_scm_start(o, &timed_out);
            if (timed_out) o->event("game-scm-timeout", 1);
            else o->event("game-scm", outcome);
        } else if (scm_mode == SH_GAME_SCM_OFF) o->event("game-scm", SH_INSTALL_SCM_OFF);
    }
    HKEY active = NULL, machine = NULL;
    int result = 42;
    struct saved_value values[3] = {0};
    /* dock-steam-readback state; declared here so every `goto done` finds it set. */
    uint64_t dock_last_turn = 0, dock_max_gap = 0, dock_last_readback = 0, dock_running_at = 0;
    int32_t dock_readbacks = 0, dock_reasserted = 0;
    bool dock_running_readback = false, dock_reassert_on = dock_reassert_wanted(), dock_readback_on = dock_readback_wanted();
    /* dock-steam-views state; declared here so every `goto done` finds it set. */
    struct view_mirror dock_view = {0};
    int32_t dock_view_bits = INT32_MIN, dock_probe_last = INT32_MIN, dock_view_turns = 0;
    bool dock_views_on = view_mirror_wanted(), dock_probe_on = dock_views_on || dock_readback_on, dock_view_running = false;
    uint64_t dock_view_last = 0;
    struct sh_friends friends;
    bool friends_started = false;
    struct sh_input input = {0};   /* dock-steam-input; zeroed so every `goto done` can end it */
    struct sh_web_helper web_helper = {0};   /* dock-web-helper; declared here so every `goto done` finds it set */
    /* ml1990: the public app sets MADEIRA_STEAM_HOST_CEG=1 only for an app
     * whose depot manifests flag CustomExecutable files, and records them in
     * the manifest's CheckGuid block. Failure never launches the game.
     * MADEIRA_DOCK_CEG=0 restores the previous direct LaunchApp.
     */
    if (wide_flag(L"MADEIRA_STEAM_HOST_CEG", L'1')) {
        if (wide_flag(L"MADEIRA_DOCK_CEG", L'0')) o->event("ceg-disabled", 1);
        else {
            /* ml2000: Valve's client reaches its own client service through
             * the service manager; start Wine's if this session lacks one.
             * It stays up for the game run and is ended at host exit.
             * MADEIRA_DOCK_CEG_SCM=0 restores the ml1990 behaviour.
             */
            int32_t scm = wide_flag(L"MADEIRA_DOCK_CEG_SCM", L'0') ? 0 : sh_ceg_scm_prepare(o, module);
            if (scm) {
                o->event("ceg-result", scm);
                result = 49;
                goto done;
            }
            result = prepare_custom_binaries(module, client_user, api, o, pipe, appid, layout);
            if (result) goto done;
            result = 42;
        }
    } else if (wide_flag(L"MADEIRA_DOCK_CLIENT_SERVICE", L'1')) {
        /* [dock-client-service] Off unless set to 1. Never decides whether
         * the game launches: without the service it runs as before. */
        sh_client_service_prepare(o, module);
    }
    /* [dock-code42-log] Both opens are tried so the log names which key (if
     * either) is missing; the result is the same as before: either one
     * failing ends the launch with 42.
     */
    int32_t created = 0;
    LSTATUS active_status = open_or_create(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, &active, &created);
    LSTATUS machine_status = open_or_create(HKEY_LOCAL_MACHINE, L"Software\\Valve\\Steam", KEY_WOW64_32KEY, &machine, &created);
    if (created) o->event("launch-registry-created", created);
    if (active_status != ERROR_SUCCESS || machine_status != ERROR_SUCCESS) {
        o->event("launch-discovery-open-active", (int32_t)active_status);
        o->event("launch-discovery-open-machine", (int32_t)machine_status);
        goto done;
    }
    values[0] = (struct saved_value){.key=active, .name=L"pid"};
    values[1] = (struct saved_value){.key=active, .name=L"ActiveUser"};
    values[2] = (struct saved_value){.key=machine, .name=L"SteamPID"};
    int publish_step = !publish(&values[0], GetCurrentProcessId()) ? 1 :
                       !publish(&values[1], (DWORD)steamid) ? 2 :
                       !publish(&values[2], GetCurrentProcessId()) ? 3 : 0;
    if (publish_step) {
        o->event("launch-discovery-publish-step", publish_step);
        o->event("launch-discovery-publish-what", publish_fail.what);
        o->event("launch-discovery-publish-status", publish_fail.status);
        o->event("launch-discovery-publish-type", publish_fail.type);
        o->event("launch-discovery-publish-size", publish_fail.size);
        goto done;
    }
    o->event("launch-client-discovery-published", 1);
    if (view_split()) o->event("launch-view-split", dock_views_on ? 1 : 0);   /* 1: the mirror below runs; 0: it is off, the game may find no Steam */
    if (dock_readback_on) o->event("launch-discovery-readback", dock_readback(values));
    if (dock_probe_on) {   /* dock-steam-views: what the game would see before the mirror, the mirror, and what it sees after it */
        LSTATUS view_error = ERROR_SUCCESS;
        o->event("launch-host-pid", (int32_t)GetCurrentProcessId());
        o->event("launch-steamapi-probe-pre", dock_steamapi_probe(GetCurrentProcessId()));
        if (dock_views_on) {
            dock_view_bits = view_mirror_publish(&dock_view, active, GetCurrentProcessId(), (DWORD)steamid, &view_error);
            o->event(dock_view_bits < 0 ? "launch-view-error" : "launch-view-mirror", dock_view_bits < 0 ? (int32_t)view_error : dock_view_bits);
        }
        dock_probe_last = dock_steamapi_probe(GetCurrentProcessId());
        o->event("launch-steamapi-probe", dock_probe_last);
    }
    SetConsoleCtrlHandler(on_control, TRUE);
    if (sh_web_helper_wanted() && !web_helper_bring_up(&web_helper, module, api, o, pipe)) {   /* needs the published pid; before the game asks */
        result = SH_CALLBACK_INVALID;
        goto done;
    }
    uint64_t gameid = appid;
    uint64_t call = ((launch_fn)(*(void ***)manager)[2])(manager, &gameid, launch_option, 0, user_arguments);
    o->event("launch-request-submitted", call != 0);
    dock_last_readback = o->now_ms();
    if (dock_readback_on) o->event("launch-discovery-readback", dock_readback(values));
    if (!call) { result = 43; goto done; }
    sh_friends_init(&friends, module, engine, user, pipe, steamid, appid, layout, o);
    friends_started = true;
    sh_input_init(&input, module, engine, pipe, appid, expected, layout, o);
    uint64_t begin = o->now_ms(), stopped_at = 0;
    bool seen_running = false, result_received = false, result_rejected = false;
    /* ml1970: a content refusal keeps Valve's client alive while it installs
     * what the launch needs, then asks it again. It never turns a refusal
     * into a launch: only Valve's own later success starts the game.
     * MADEIRA_DOCK_CONTENT_WAIT=0 restores the immediate failure.
     */
    wchar_t wait_flag[4] = {0};
    bool content_wait = !(GetEnvironmentVariableW(L"MADEIRA_DOCK_CONTENT_WAIT", wait_flag, 4) == 1 &&
                          wait_flag[0] == L'0');
    /* ml2011: a configuration refusal right after sign-in waits for Valve's client to
     * receive the app's configuration. MADEIRA_DOCK_CONFIG_WAIT=0 fails immediately.
     */
    wchar_t config_flag[4] = {0};
    bool config_wait = !(GetEnvironmentVariableW(L"MADEIRA_DOCK_CONFIG_WAIT", config_flag, 4) == 1 &&
                         config_flag[0] == L'0');
    uint64_t config_began = 0;
    /* ml2015: "another session is playing" also comes back for a session that
     * ended without telling Steam (the app was closed under a running game):
     * Steam's servers keep it until that connection times out. The host asks
     * again for a bounded time; a session that is really playing elsewhere
     * still fails once the bound passes. MADEIRA_DOCK_SESSION_WAIT=0 fails
     * immediately.
     */
    wchar_t session_flag[4] = {0};
    bool session_wait = !(GetEnvironmentVariableW(L"MADEIRA_DOCK_SESSION_WAIT", session_flag, 4) == 1 &&
                          session_flag[0] == L'0');
    uint64_t session_began = 0;
    uint64_t wait_began = 0, retry_at = 0;
    unsigned retries = 0;
    int32_t logged_error = INT32_MIN;
    /* ml2020: Valve's client stops reporting the game as running when the
     * program it started exits, also when that program only handed over to a
     * launcher that restarts itself or starts the game later. The game's own
     * process tree is followed while it runs (hold.c); after the report ends,
     * the session is held while a member still shows a window or is young.
     * MADEIRA_DOCK_KEEP_ALIVE=0 ends it 3 s after the report as before; a
     * `;` list of image names adds programs outside the tree to it.
     */
    static wchar_t keep_value[1024];
    DWORD keep_length = GetEnvironmentVariableW(L"MADEIRA_DOCK_KEEP_ALIVE", keep_value, 1024);
    if (keep_length >= 1024) keep_value[0] = 0;
    enum sh_keep_alive_mode keep_mode = sh_keep_alive_mode(keep_length ? keep_value : NULL);
    static struct sh_hold hold;
    sh_hold_init(&hold, keep_mode == SH_KEEP_ALIVE_OFF ? NULL : keep_value);
    hold.ignore = web_helper.pid;   /* dock-web-helper: Dock's own child, not the game's */
    uint64_t held_since = 0;
    bool held = false;
    result = 44;
    while (!InterlockedCompareExchange(&interrupted, 0, 0)) {
        {   /* dock-steam-readback: the loop gap and the experiments */
            uint64_t now = o->now_ms();
            if (dock_last_turn && now - dock_last_turn > dock_max_gap) dock_max_gap = now - dock_last_turn;
            dock_last_turn = now;
            if (seen_running && !dock_running_at) dock_running_at = now;
            if (dock_readback_on && !seen_running && dock_readbacks < 40 && now - dock_last_readback >= 1000) {
                dock_last_readback = now;
                ++dock_readbacks;
                o->event("launch-discovery-readback", dock_readback(values));
                o->event("launch-loop-gap-ms", (int32_t)(dock_max_gap > 600000 ? 600000 : dock_max_gap));
                dock_max_gap = 0;
            }
            if (dock_probe_on && !seen_running && dock_view_turns < 40 && now - dock_view_last >= 1000) {
                /* dock-steam-views: a node that appears while the game starts is covered; an event only when a mask changes */
                LSTATUS view_error = ERROR_SUCCESS;
                int32_t view_bits = dock_views_on ? view_mirror_publish(&dock_view, active, GetCurrentProcessId(), (DWORD)steamid, &view_error) : dock_view_bits;
                int32_t probe_bits = dock_steamapi_probe(GetCurrentProcessId());
                dock_view_last = now;
                ++dock_view_turns;
                if (view_bits != dock_view_bits) {
                    dock_view_bits = view_bits;
                    o->event(view_bits < 0 ? "launch-view-error" : "launch-view-mirror", view_bits < 0 ? (int32_t)view_error : view_bits);
                }
                if (probe_bits != dock_probe_last) {
                    dock_probe_last = probe_bits;
                    o->event("launch-steamapi-probe-t", probe_bits);
                }
            }
            if (dock_probe_on && dock_running_at && !dock_view_running && now - dock_running_at >= 5000) {
                dock_view_running = true;
                o->event("launch-steamapi-probe-running", dock_steamapi_probe(GetCurrentProcessId()));
            }
            if (dock_readback_on && dock_running_at && !dock_running_readback && now - dock_running_at >= 5000) {
                dock_running_readback = true;
                o->event("launch-discovery-readback-running", dock_readback(values));
            }
            if (dock_reassert_on && !seen_running) dock_reasserted += dock_reassert(values);
        }
        for (unsigned batch = 0; batch < 64; ++batch) {
            struct sh_callback cb = {0};
            if (!api->get_callback(pipe, &cb)) break;
            bool valid = cb.id > 0 && cb.size >= 0 && (!cb.size || cb.data);
            if (valid && friends_started) sh_friends_callback(&friends, cb.id, cb.data, cb.size);
            if (valid && cb.id == 703 && cb.size >= 16) {
                uint64_t finished; int32_t kind; uint32_t size;
                memcpy(&finished, cb.data, 8);
                memcpy(&kind, (char *)cb.data+8, 4);
                memcpy(&size, (char *)cb.data+12, 4);
                if (finished == call) {
                    /* Do not print the error-detail string: it can contain
                     * private paths. Only decode the fixed numeric result.
                     */
                    /* This client reports 524 bytes: 8-byte GameID, 4-byte
                     * EAppError and 512 detail bytes, without tail padding.
                     */
                    unsigned char payload[524] = {0};
                    bool failed = false;
                    bool read = kind == 1270027 && size == sizeof(payload) &&
                        ((call_result_fn)(*(void ***)engine)[33])(
                            engine, pipe, call, payload, sizeof(payload), kind, &failed);
                    int32_t error = -1;
                    bool decoded = read && !failed && sh_decode_launch_result(payload, size, gameid, &error);
                    bool missing_option = decoded && error == 22 && sh_launch_option_missing(payload, size, launch_option);
                    if (missing_option) o->event("launch-option-missing", (int32_t)launch_option);
                    /* Repeated requests while waiting report only changes,
                     * keeping the bounded report file small.
                     */
                    if (error != logged_error || !decoded) {
                        o->event("launch-result-kind", kind);
                        o->event("launch-result-size", (int32_t)size);
                        o->event("launch-client-error", error);
                        logged_error = error;
                    }
                    result_received = decoded && error == 0;
                    result_rejected = !result_received;
                    if (result_received && wait_began) o->event("launch-update-ready", (int32_t)retries);
                    if (!result_received && decoded && content_wait && !seen_running &&
                        sh_launch_error_waits_for_content(error) &&
                        (!wait_began || o->now_ms() - wait_began < SH_CONTENT_WAIT_MS)) {
                        if (!wait_began) {
                            wait_began = o->now_ms();
                            o->event("launch-update-wait", error);
                        }
                        retry_at = o->now_ms() + sh_launch_retry_delay_ms(retries);
                        result_rejected = false;
                    }
                    else if (!result_received && decoded && config_wait && !seen_running && !missing_option &&
                             sh_launch_error_waits_for_config(error) &&
                             (!config_began || o->now_ms() - config_began < SH_CONFIG_WAIT_MS)) {
                        if (!config_began) {
                            config_began = o->now_ms();
                            o->event("launch-config-wait", error);
                        }
                        retry_at = o->now_ms() + SH_CONFIG_RETRY_MS;
                        result_rejected = false;
                    }
                    else if (!result_received && decoded && session_wait && !seen_running &&
                             sh_launch_error_waits_for_session(error) &&
                             (!session_began || o->now_ms() - session_began < SH_SESSION_WAIT_MS)) {
                        if (!session_began) {
                            session_began = o->now_ms();
                            o->event("launch-session-wait", error);
                        }
                        retry_at = o->now_ms() + SH_SESSION_RETRY_MS;
                        result_rejected = false;
                    }
                    /* A game can start before this callback is decoded. Keep
                     * serving it until exit even if a result is rejected.
                     */
                }
            }
            api->free_callback(pipe);
            if (!valid) { result = SH_CALLBACK_INVALID; goto done; }
        }
        bool running = ((running_fn)(*(void ***)client_user)[67])(client_user, &gameid);
        if (running && !seen_running) {
            o->event("launch-game-running", 1);
            seen_running = true;
            retry_at = 0;
        }
        bool holding = false;
        if (keep_mode != SH_KEEP_ALIVE_OFF && seen_running) {
            /* Polled while the game runs too, so the tree is known by the time
             * the report ends; at most one snapshot a second. */
            holding = sh_hold_poll(&hold, o) && !running;
            if (holding && !held) {
                held = true;
                held_since = o->now_ms();
                o->event("launch-keep-alive", (int32_t)hold.holders);
            }
        }
        if (running || holding) stopped_at = 0;
        else if (seen_running) {
            if (!stopped_at) stopped_at = o->now_ms();
            if (o->now_ms() - stopped_at >= 3000) {
                if (held) o->event("launch-keep-alive-held", (int32_t)((o->now_ms() - held_since) / 1000));
                o->event("launch-game-ended", 1);
                result = result_received && !result_rejected ? 0 : 46;
                break;
            }
        }
        sh_friends_poll(&friends, running);
        sh_input_poll(&input, running);
        if (retry_at && !seen_running && o->now_ms() >= retry_at) {
            retry_at = 0;
            call = ((launch_fn)(*(void ***)manager)[2])(manager, &gameid, launch_option, 0, user_arguments);
            ++retries;
            if (retries <= 3 || retries % 60 == 0) o->event("launch-update-retry", (int32_t)retries);
            if (!call) { result = 43; goto done; }
            begin = o->now_ms();
        }
        if (retry_at) { o->sleep_ms(dock_sleep_ms(o, begin)); continue; }
        if (!seen_running && result_rejected && o->now_ms() - begin > 5000) {
            if (config_began) o->event("launch-config-gave-up", (int32_t)retries);
            if (session_began) o->event("launch-session-gave-up", (int32_t)retries);
            result = wait_began ? 48 : 45;
            break;
        }
        if (!seen_running && o->now_ms() - begin > 90000) break;
        o->sleep_ms(dock_sleep_ms(o, begin));
    }
done:
    if (friends_started) sh_friends_end(&friends);
    sh_input_end(&input);
    sh_web_helper_end(&web_helper, o);
    view_mirror_restore(&dock_view);   /* dock-steam-views: before the 64-bit restore below (the same key without Wow6432Node) */
    SetConsoleCtrlHandler(on_control, FALSE);
    bool restored = true;
    /* Another Steam process may have claimed registration while this host was
     * alive. Never restore account metadata over a different current PID.
     */
    if (values[0].changed) {
        DWORD current = 0, bytes = sizeof(current), type = 0;
        if (RegQueryValueExW(active, L"pid", NULL, &type, (BYTE *)&current, &bytes) != ERROR_SUCCESS ||
            type != REG_DWORD || current != GetCurrentProcessId()) restored = false;
    }
    if (restored)
        for (int i = 2; i >= 0; --i) if (!restore(&values[i])) restored = false;
    if (dock_reassert_on) o->event("launch-discovery-reasserted", dock_reasserted);
    o->event("launch-discovery-restored", restored);
    if (machine) RegCloseKey(machine);
    if (active) RegCloseKey(active);
    if (!restored) result = 47;
    o->event("launch-host-result", result);
    return result;
}
#else
int sh_launch(HMODULE module, void *engine, void *client_user,
              const struct sh_api *api, const struct sh_observer *o,
              int32_t pipe, int32_t user, uint64_t steamid, uint32_t appid,
              const struct dock_client_layout *layout)
{
    (void)module; (void)engine; (void)client_user; (void)api; (void)o;
    (void)pipe; (void)user; (void)steamid; (void)appid; (void)layout;
    return 40;
}
#endif
