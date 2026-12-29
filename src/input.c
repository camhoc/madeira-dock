/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 125hz
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md
 * dock-steam-input: load and activate a game's own Steam Input layout. Slots and
 * ABI: docs/CLIENT_LAYOUTS.md, "Steam Input activation".
 */
#include "input.h"
#include "input_manifest.h"
#include <tlhelp32.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _WIN64
#define SH_INPUT_MAX_FILE (4u << 20)
#define SH_INPUT_MAX_DEPTH 6
#define SH_INPUT_MAX_ENTRIES 50000

typedef void *(__thiscall *get_controller_fn)(void *, int32_t);
/* void ActivateConfig(uint32 controllerIndex, AppId_t appId, bool); the IPC
 * wrapper serializes exactly these and waits for its reply. */
typedef void (__thiscall *activate_fn)(void *, uint32_t, uint32_t, bool);
/* LoadConfigFromVDFString(uint32 controllerIndex, AppId_t appId, const char *vdf,
 * const char *optional, uint64 value, const struct load_source *source): the engine
 * queues the layout ("Add to Config Cache Request"); it does nothing when source is
 * NULL, copies its 28 bytes, and keeps optional (may be NULL) and value. Pointers
 * are valid here because Valve's client runs in this process. */
struct load_source {
    uint32_t a; uint8_t b; uint32_t c; uint16_t d; uint32_t e; uint8_t f; uint32_t kind;
};
_Static_assert(sizeof(struct load_source) == 28, "LoadConfigFromVDFString source");
typedef void (__thiscall *load_fn)(void *, uint32_t, uint32_t, const char *, const char *, uint64_t,
                                    const struct load_source *);

static const uint64_t due_ms[] = {3000, 10000, 30000};

/* 0 off, 1 flag false, 2 flag true. */
static int wanted(void)
{
    wchar_t v[4] = {0};
    if (GetEnvironmentVariableW(L"MADEIRA_DOCK_INPUT_ACTIVATE", v, 4) != 1) return 0;
    return v[0] == L'1' ? 1 : v[0] == L'2' ? 2 : 0;
}

/* A file's bytes, NUL-terminated; NULL when missing, empty or too large. */
static char *read_file(const wchar_t *path, size_t *length)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER size;
    char *data = NULL;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= SH_INPUT_MAX_FILE) {
        data = malloc((size_t)size.QuadPart + 1);
        DWORD got = 0;
        if (data && ReadFile(file, data, (DWORD)size.QuadPart, &got, NULL) && got == (DWORD)size.QuadPart) {
            data[got] = 0;
            *length = got;
        } else {
            free(data);
            data = NULL;
        }
    }
    CloseHandle(file);
    return data;
}

/* Depth-first search for name under folder (path holds folder on entry, the
 * match on success). Reparse points are not followed. */
static bool find_file(wchar_t *path, size_t capacity, const wchar_t *name, int depth, unsigned *entries)
{
    size_t base = wcslen(path);
    if (base + 3 >= capacity) return false;
    wcscpy(path + base, L"\\*");
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(path, &found);
    path[base] = 0;
    if (search == INVALID_HANDLE_VALUE) return false;
    bool hit = false;
    do {
        if (++*entries > SH_INPUT_MAX_ENTRIES) break;
        const wchar_t *n = found.cFileName;
        if (!wcscmp(n, L".") || !wcscmp(n, L"..")) continue;
        size_t len = wcslen(n);
        if (base + 1 + len + 1 >= capacity) continue;
        bool folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!folder && !_wcsicmp(n, name)) {
            path[base] = L'\\';
            wcscpy(path + base + 1, n);
            hit = true;
            break;
        }
        if (folder && depth > 0 && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            path[base] = L'\\';
            wcscpy(path + base + 1, n);
            if (find_file(path, capacity, name, depth - 1, entries)) { hit = true; break; }
            path[base] = 0;
        }
    } while (FindNextFileW(search, &found));
    FindClose(search);
    if (!hit) path[base] = 0;
    return hit;
}

/* The game's layout text for the controller type, or NULL. */
static char *load_layout(const wchar_t *install_dir, const struct sh_observer *o)
{
    static wchar_t path[32768];
    if (!install_dir || !install_dir[0] || wcslen(install_dir) >= 32000) { o->event("input-manifest-found", -1); return NULL; }
    wcscpy(path, install_dir);
    size_t n = wcslen(path);
    while (n && (path[n - 1] == L'\\' || path[n - 1] == L'/')) path[--n] = 0;
    unsigned entries = 0;
    bool found = find_file(path, sizeof path / sizeof path[0], L"steam_input_manifest.vdf", SH_INPUT_MAX_DEPTH, &entries);
    o->event("input-manifest-found", found);
    if (!found) return NULL;
    size_t length = 0;
    char *manifest = read_file(path, &length);
    o->event("input-manifest-bytes", manifest ? (int32_t)length : -1);
    if (!manifest) return NULL;
    char type[64] = "controller_xbox360";
    wchar_t wide[64] = {0};
    DWORD got = GetEnvironmentVariableW(L"MADEIRA_DOCK_INPUT_TYPE", wide, 64);
    if (got && got < 63) {
        size_t i = 0;
        for (; wide[i] && i < 63 && wide[i] < 128; ++i) type[i] = (char)wide[i];
        type[i] = 0;
    }
    char relative[512];
    bool named = sh_input_manifest_path(manifest, length, type, relative, sizeof relative);
    if (!named && !got) named = sh_input_manifest_path(manifest, length, "controller_xboxone", relative, sizeof relative);
    free(manifest);
    o->event("input-layout-named", named);
    if (!named) return NULL;
    /* Beside the manifest. */
    wchar_t *slash = wcsrchr(path, L'\\');
    if (!slash) return NULL;
    size_t at = (size_t)(slash - path) + 1;
    int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, relative, -1, path + at, (int)(32768 - at));
    if (written <= 0) { o->event("input-layout-bytes", -2); return NULL; }
    for (wchar_t *q = path + at; *q; ++q) if (*q == L'/') *q = L'\\';
    char *vdf = read_file(path, &length);
    o->event("input-layout-bytes", vdf ? (int32_t)length : -1);
    return vdf;
}


/* ---- overlay flag (MADEIRA_DOCK_INPUT_OVERLAY=1) ----
 * Deadlock's CCitadelSteamInputHandler (client.dll) starts Steam Input only when
 * ISteamUtils::IsOverlayEnabled() is true. Valve's client answers it by calling the
 * IsOverlayEnabled export of the GameOverlayRenderer64.dll that steam_api loads into
 * the game, and that export only returns a byte flag: `movzx eax, byte [rip+d]; ret`.
 * The overlay sets the flag once it has hooked the game's presents and met Steam's
 * overlay UI, which never happens under Madeira, so the answer stays false.
 *
 * Dock finds that module in each game process, decodes the flag's address from the
 * export's own bytes (nothing pinned to an overlay build; any other code shape is
 * left alone), and sets it to 1. Madeira's wineserver refuses cross-process writes on
 * iOS, where every Windows process is a pseudo-process of one Unix task; Dock checks
 * through the game's handle (reads are allowed) that the module's header reads the
 * same at the same address from here before it touches anything, and reads the flag
 * back through that handle afterwards. */
#include <psapi.h>
#define SH_OVERLAY_WINDOW_MS 180000u
#define SH_OVERLAY_POLL_MS 1000u

static bool overlay_wanted(void)
{
    wchar_t v[4] = {0};
    return GetEnvironmentVariableW(L"MADEIRA_DOCK_INPUT_OVERLAY", v, 4) == 1 && v[0] == L'1';
}

static bool remote_read(HANDLE process, uintptr_t at, void *out, size_t bytes)
{
    SIZE_T got = 0;
    return ReadProcessMemory(process, (const void *)at, out, bytes, &got) && got == bytes;
}

/* The export's address, read through the game's handle; 0 when absent. */
static uintptr_t remote_export(HANDLE process, uintptr_t base, const char *name)
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    if (!remote_read(process, base, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew <= 0 || dos.e_lfanew > 0x1000 ||
        !remote_read(process, base + (uintptr_t)dos.e_lfanew, &nt, sizeof nt) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return 0;
    IMAGE_DATA_DIRECTORY dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    IMAGE_EXPORT_DIRECTORY exports;
    if (!dir.VirtualAddress || !remote_read(process, base + dir.VirtualAddress, &exports, sizeof exports) ||
        exports.NumberOfNames > 4096)
        return 0;
    size_t length = strlen(name);
    for (DWORD i = 0; i < exports.NumberOfNames; ++i) {
        DWORD name_rva = 0;
        WORD ordinal = 0;
        char text[64] = {0};
        if (!remote_read(process, base + exports.AddressOfNames + 4u * i, &name_rva, 4) ||
            !remote_read(process, base + name_rva, text, length + 1) || memcmp(text, name, length + 1))
            continue;
        DWORD function = 0;
        if (!remote_read(process, base + exports.AddressOfNameOrdinals + 2u * i, &ordinal, 2) ||
            ordinal >= exports.NumberOfFunctions ||
            !remote_read(process, base + exports.AddressOfFunctions + 4u * ordinal, &function, 4) || !function)
            return 0;
        if (function >= dir.VirtualAddress && function < dir.VirtualAddress + dir.Size) return 0;   /* forwarder */
        return base + function;
    }
    return 0;
}

/* 1 set, 2 was already set; negative: -1 open, -2 module not loaded yet, -3 no export,
 * -4 unexpected code shape, -5 address space not shared, -6 write did not hold. */
static int overlay_flag(uint32_t pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) return -1;
    int result = -2;
    HMODULE modules[512];
    DWORD needed = 0;
    uintptr_t base = 0;
    if (K32EnumProcessModules(process, modules, sizeof modules, &needed)) {
        DWORD count = needed / sizeof modules[0];
        if (count > 512) count = 512;
        for (DWORD i = 0; i < count && !base; ++i) {
            wchar_t name[MAX_PATH] = {0};
            if (K32GetModuleBaseNameW(process, modules[i], name, MAX_PATH) && !_wcsicmp(name, L"GameOverlayRenderer64.dll"))
                base = (uintptr_t)modules[i];
        }
    }
    if (base) {
        result = -3;
        uintptr_t function = remote_export(process, base, "IsOverlayEnabled");
        unsigned char code[8];
        if (function && remote_read(process, function, code, sizeof code)) {
            result = -4;
            /* movzx eax, byte ptr [rip+disp32] ; ret */
            if (code[0] == 0x0f && code[1] == 0xb6 && code[2] == 0x05 && code[7] == 0xc3) {
                int32_t disp;
                memcpy(&disp, code + 3, 4);
                uintptr_t flag = function + 7 + (intptr_t)disp;
                unsigned char header[256], here[256], value = 0;
                result = -5;
                if (remote_read(process, base, header, sizeof header) && !IsBadReadPtr((const void *)base, sizeof here)) {
                    memcpy(here, (const void *)base, sizeof here);
                    if (!memcmp(header, here, sizeof here) && remote_read(process, flag, &value, 1) &&
                        !IsBadReadPtr((const void *)flag, 1) && *(volatile unsigned char *)flag == value) {
                        if (value) result = 2;
                        else {
                            result = -6;
                            if (!IsBadWritePtr((void *)flag, 1)) {
                                *(volatile unsigned char *)flag = 1;
                                if (remote_read(process, flag, &value, 1) && value == 1) result = 1;
                            }
                        }
                    }
                }
            }
        }
    }
    CloseHandle(process);
    return result;
}

static bool under(const wchar_t *path, const wchar_t *dir)
{
    size_t n = wcslen(dir);
    while (n && (dir[n - 1] == L'\\' || dir[n - 1] == L'/')) n--;
    return n && !_wcsnicmp(path, dir, n) && (path[n] == L'\\' || path[n] == L'/');
}

static void overlay_poll(struct sh_input *in, uint64_t now)
{
    if (in->overlay_polled_ms && now - in->overlay_polled_ms < SH_OVERLAY_POLL_MS) return;
    in->overlay_polled_ms = now;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry = {0};
    entry.dwSize = sizeof entry;
    static wchar_t image[32768];
    if (Process32FirstW(snapshot, &entry)) do {
        uint32_t pid = entry.th32ProcessID;
        bool done = false;
        for (unsigned i = 0; i < in->overlay_count; ++i) done |= in->overlay_pids[i] == pid;
        if (done || !pid || pid == GetCurrentProcessId() ||
            in->overlay_count >= sizeof in->overlay_pids / sizeof in->overlay_pids[0])
            continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) continue;
        DWORD length = 32768;
        bool game = QueryFullProcessImageNameW(process, 0, image, &length) && length < 32768 && under(image, in->install_dir);
        CloseHandle(process);
        if (!game) continue;
        int result = overlay_flag(pid);
        if (result == -2) continue;               /* steam_api has not loaded it yet: next poll */
        in->overlay_pids[in->overlay_count++] = pid;
        in->o->event("input-overlay-process", (int32_t)in->overlay_count);
        in->o->event("input-overlay-flag", result);
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
}

void sh_input_init(struct sh_input *in, HMODULE module, void *engine, int32_t pipe, uint32_t appid,
                   const wchar_t *install_dir, const struct dock_client_layout *layout,
                   const struct sh_observer *o)
{
    memset(in, 0, sizeof *in);
    in->o = o;
    in->appid = appid;
    if (overlay_wanted() && install_dir && install_dir[0]) {
        size_t n = wcslen(install_dir) + 1;
        in->install_dir = malloc(n * sizeof(wchar_t));
        if (in->install_dir) memcpy(in->install_dir, install_dir, n * sizeof(wchar_t));
        in->overlay = in->install_dir != NULL;
        o->event("input-overlay-wanted", in->overlay);
    }
    int mode = wanted();
    if (!mode) return;
    uintptr_t base = (uintptr_t)module;
    if (!layout || !layout->engine_controller || !layout->controller_activate || !layout->controller_load ||
        !dock_method_is(base, engine, 66, layout->engine_controller)) {
        o->event("input-activate-available", 0);
        return;
    }
    void *controller = ((get_controller_fn)(*(void ***)engine)[66])(engine, pipe);
    if (!dock_method_is(base, controller, layout->slot_activate, layout->controller_activate) ||
        !dock_method_is(base, controller, layout->slot_load, layout->controller_load)) {
        o->event("input-activate-available", 0);
        return;
    }
    in->controller = controller;
    in->layout = layout;
    in->flag = mode == 2;
    o->event("input-activate-available", mode);
    in->vdf = load_layout(install_dir, o);
}

void sh_input_poll(struct sh_input *in, bool game_running)
{
    if (!game_running || !in->o) return;
    uint64_t now = in->o->now_ms();
    if (!in->running_ms) in->running_ms = now;
    if (in->overlay && now - in->running_ms <= SH_OVERLAY_WINDOW_MS) overlay_poll(in, now);
    if (!in->controller || in->done >= sizeof due_ms / sizeof due_ms[0]) return;
    if (now - in->running_ms < due_ms[in->done]) return;
    void **v = *(void ***)in->controller;
    if (in->vdf) {
        /* As SteamUI fills it for a game (kind 1; 4 is for Steam's own apps). */
        struct load_source source = {1, 0, UINT32_MAX, 0, UINT32_MAX, 0, 1};
        ((load_fn)v[in->layout->slot_load])(in->controller, 0, in->appid, in->vdf, NULL, 0, &source);
        in->o->event("input-load", (int32_t)in->done + 1);
    }
    ((activate_fn)v[in->layout->slot_activate])(in->controller, 0, in->appid, in->flag);
    in->o->event("input-activate", (int32_t)++in->done);
}

void sh_input_end(struct sh_input *in)
{
    free(in->vdf);
    free(in->install_dir);
    in->vdf = NULL;
    in->install_dir = NULL;
}
#else
void sh_input_init(struct sh_input *in, HMODULE module, void *engine, int32_t pipe, uint32_t appid,
                   const wchar_t *install_dir, const struct dock_client_layout *layout,
                   const struct sh_observer *o)
{
    (void)module; (void)engine; (void)pipe; (void)appid; (void)install_dir; (void)layout; (void)o;
    memset(in, 0, sizeof *in);
}
void sh_input_poll(struct sh_input *in, bool game_running) { (void)in; (void)game_running; }
void sh_input_end(struct sh_input *in) { (void)in; }
#endif
