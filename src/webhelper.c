/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright 2026 camhawk
 * Madeira Converter Exception: see LICENSE-EXCEPTION.md
 * dock-web-helper: see webhelper.h.
 */
#include "webhelper.h"
#include <stdio.h>
#include <wchar.h>

#define ROOT_MAX 260
#define COMMAND_MAX 4096

bool sh_web_helper_wanted(void)
{
    wchar_t value[4] = {0};
    return GetEnvironmentVariableW(L"MADEIRA_DOCK_WEB_HELPER", value, 4) == 1 && value[0] == L'1';
}

static bool is_file(const wchar_t *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* The helper and the browser library beside it, both under this Steam folder. */
static bool helper_in(const wchar_t *root, wchar_t *program, size_t cap)
{
    wchar_t library[ROOT_MAX + 64];
    int n = swprintf(program, cap, L"%ls\\bin\\cef\\cef.win64\\steamwebhelper.exe", root);
    int m = swprintf(library, ROOT_MAX + 64, L"%ls\\bin\\cef\\cef.win64\\libcef.dll", root);
    return n > 0 && m > 0 && is_file(program) && is_file(library);
}

static bool client_folder(HMODULE client, wchar_t *root)
{
    DWORD n = GetModuleFileNameW(client, root, ROOT_MAX);
    if (!n || n >= ROOT_MAX) return false;
    wchar_t *slash = wcsrchr(root, L'\\');
    if (!slash) return false;
    *slash = 0;
    return true;
}

bool sh_web_helper_start(struct sh_web_helper *helper, HMODULE client, const struct sh_observer *o)
{
    static const wchar_t *const roots[] = {L"C:\\Program Files\\Steam Web Helper", L"C:\\Program Files\\Steam Big Picture"};
    wchar_t steam[ROOT_MAX], root[ROOT_MAX], program[ROOT_MAX + 64], cache[ROOT_MAX + 32], logs[ROOT_MAX + 8];
    static wchar_t command[COMMAND_MAX];
    int32_t source = helper_in(roots[0], program, ROOT_MAX + 64) ? 1 : helper_in(roots[1], program, ROOT_MAX + 64) ? 2 : 0;
    if (!source || !client_folder(client, steam)) {
        o->event("web-helper-missing", 1);
        return false;
    }
    wcscpy(root, roots[source - 1]);
    o->event("web-helper-source", source);   /* 1: the folder Madeira downloads it to, 2: Steam Big Picture's */
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", cache, ROOT_MAX);
    if (!n || n >= ROOT_MAX - 32) wcscpy(cache, root);
    wcscat(cache, L"\\Steam");
    CreateDirectoryW(cache, NULL);
    wcscat(cache, L"\\htmlcache");
    swprintf(logs, ROOT_MAX + 8, L"%ls\\logs", root);
    CreateDirectoryW(logs, NULL);
    /* The switches steam.exe itself passes (the strings are in Valve's
     * chromehtml.dll). --disable-features must be there: Madeira's own
     * additions for this program are spliced into that list. */
    int length = swprintf(command, COMMAND_MAX,
        L"\"%ls\" -nocrashdialog \"-lang=en_US\" \"-cachedir=%ls\" \"-steampid=%lu\" \"-buildid=0\" \"-steamid=0\""
        L" \"-logdir=%ls\" \"-uimode=7\" \"-startcount=0\" \"-steamuniverse=Public\" \"-realm=Global\""
        L" \"-clientui=%ls\\clientui\" \"-steampath=%ls\\steam.exe\" \"-launcher=0\""
        L" --valve-enable-site-isolation --enable-smooth-scrolling --password-store=basic"
        L" \"--log-file=%ls\\cef_log.txt\" --disable-quick-menu"
        L" \"--disable-features=SpareRendererForSitePerProcess,DcheckIsFatal\"",
        program, cache, (unsigned long)GetCurrentProcessId(), logs, root, steam, logs);
    if (length <= 0 || length >= COMMAND_MAX) {
        o->event("web-helper-start-error", ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process = {0};
    if (!CreateProcessW(program, command, NULL, NULL, FALSE, 0, NULL, root, &startup, &process)) {
        o->event("web-helper-start-error", (int32_t)GetLastError());
        return false;
    }
    CloseHandle(process.hThread);
    helper->process = process.hProcess;
    helper->pid = process.dwProcessId;
    o->event("web-helper-started", (int32_t)process.dwProcessId);
    return true;
}

bool sh_web_helper_ready(void)
{
    wchar_t name[80];
    swprintf(name, 80, L"SteamChrome_MasterStream_spid%lu_mem-IPCWrapper", (unsigned long)GetCurrentProcessId());
    HANDLE section = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (!section) return false;
    CloseHandle(section);
    return true;
}

bool sh_web_helper_alive(const struct sh_web_helper *helper, int32_t *code)
{
    if (WaitForSingleObject(helper->process, 0) != WAIT_OBJECT_0) return true;
    DWORD status = 0;
    GetExitCodeProcess(helper->process, &status);
    *code = (int32_t)status;
    return false;
}

void sh_web_helper_end(struct sh_web_helper *helper, const struct sh_observer *o)
{
    int32_t code = 0;
    if (!helper->process) return;
    if (!sh_web_helper_alive(helper, &code)) o->event("web-helper-exited", code);
    else {
        /* Without steam.exe nothing tells it to quit; a helper left behind
         * would make the next host refuse to start. */
        TerminateProcess(helper->process, 0);
        WaitForSingleObject(helper->process, 5000);
        o->event("web-helper-ended", 1);
    }
    CloseHandle(helper->process);
    helper->process = NULL;
}
