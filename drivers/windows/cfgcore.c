/*
 * cfgcore - installs, removes and configures the ecwmidi MIDI driver.
 * See cfgcore.h.
 *
 * install expects the driver builds next to the program: ecwmidi_x64.dll and
 * ecwmidi_x86.dll on 64-bit Windows (ecwmidi_arm64.dll on ARM64), or
 * ecwmidi_x86.dll on 32-bit Windows. Each is installed as ecwmidi.dll in the
 * matching system folder and registered under Drivers32 as the first free
 * midi, midi1 ... midi9 entry.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "cfgcore.h"
#include <mmsystem.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "ecw.h"

#define DRIVERS32 L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Drivers32"
#define DLL_NAME  L"ecwmidi.dll"

/* ---- messages ---------------------------------------------------------- */

static void default_log(int error, const wchar_t *text)
{
    if (error) fwprintf(stderr, L"%ls\n", text);
    else wprintf(L"%ls\n", text);
}

static cfg_log_fn g_log = default_log;

void cfg_set_log(cfg_log_fn fn) { g_log = fn ? fn : default_log; }

void cfg_log(int error, const wchar_t *fmt, ...)
{
    wchar_t text[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(text, 1023, fmt, ap);
    va_end(ap);
    text[1023] = 0;
    g_log(error, text);
}

void cfg_error(const wchar_t *what, DWORD code)
{
    wchar_t msg[512];
    size_t n;
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, msg, 512, NULL))
        swprintf(msg, 512, L"error %lu", code);
    n = wcslen(msg);
    while (n && (msg[n - 1] == L'\r' || msg[n - 1] == L'\n' || msg[n - 1] == L' ')) msg[--n] = 0;
    cfg_log(1, L"%ls: %ls", what, msg);
}

void cfg_expand(const wchar_t *in, wchar_t *out, DWORD cch)
{
    if (!ExpandEnvironmentStringsW(in, out, cch) || !out[0]) wcsncpy(out, in, cch - 1);
    out[cch - 1] = 0;
}

/* ---- where things go --------------------------------------------------- */

/* Where the program is, so install can find the DLLs beside it. */
static void exe_dir(wchar_t *out, DWORD cch)
{
    wchar_t *slash;
    GetModuleFileNameW(NULL, out, cch);
    out[cch - 1] = 0;
    slash = wcsrchr(out, L'\\');
    if (slash) slash[1] = 0;
}

typedef struct {
    const wchar_t *dll;       /* file beside the program */
    REGSAM         view;      /* registry view of Drivers32 */
    int            wow;       /* 1: system folder is SysWOW64 */
} target;

/* The targets for this machine. Returns the count. */
static int targets(target *t)
{
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL) {
        t[0].dll = L"ecwmidi_x86.dll"; t[0].view = 0; t[0].wow = 0;
        return 1;
    }
    t[0].dll = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? L"ecwmidi_arm64.dll" : L"ecwmidi_x64.dll";
    t[0].view = KEY_WOW64_64KEY;
    t[0].wow = 0;
    t[1].dll = L"ecwmidi_x86.dll";
    t[1].view = KEY_WOW64_32KEY;
    t[1].wow = 1;
    return 2;
}

/* System folder for a target, as seen by this process. */
static int system_dir(const target *t, wchar_t *out, UINT cch)
{
    BOOL wow = FALSE;
    IsWow64Process(GetCurrentProcess(), &wow);
    if (t->wow) {
        if (!GetSystemWow64DirectoryW(out, cch)) return 0;
    } else if (wow) {
        /* A 32-bit program on 64-bit Windows reaches the native folder through Sysnative. */
        if (!GetWindowsDirectoryW(out, cch)) return 0;
        wcsncat(out, L"\\Sysnative", cch - wcslen(out) - 1);
    } else if (!GetSystemDirectoryW(out, cch)) {
        return 0;
    }
    return 1;
}

static int is_our_value(const wchar_t *data)
{
    const wchar_t *base = wcsrchr(data, L'\\');
    return _wcsicmp(base ? base + 1 : data, DLL_NAME) == 0;
}

static void slot_name(int i, wchar_t *name)
{
    if (i == 0) wcscpy(name, L"midi");
    else swprintf(name, 16, L"midi%d", i);
}

/* Finds our entry in Drivers32, or the first free midi slot. Returns 1 if
 * already registered, 0 if a free name was found, -1 if none is free. */
static int find_slot(HKEY k, wchar_t *name)
{
    int i, free_slot = -1;
    for (i = 0; i <= 9; i++) {
        wchar_t n[16], data[MAX_PATH];
        DWORD type, size = sizeof(data) - sizeof(wchar_t);
        slot_name(i, n);
        if (RegQueryValueExW(k, n, NULL, &type, (BYTE *)data, &size) == ERROR_SUCCESS && type == REG_SZ) {
            data[size / sizeof(wchar_t)] = 0;
            if (is_our_value(data)) { wcscpy(name, n); return 1; }
            if (data[0]) continue;    /* used by another driver (wdmaud.drv is the system's own) */
        }
        if (free_slot < 0) { free_slot = i; wcscpy(name, n); }
    }
    return free_slot < 0 ? -1 : 0;
}

/* %ProgramData%\Xlfdll\ECWToolkit\Banks, created if create is set. */
static int banks_dir(wchar_t *out, int create)
{
    wchar_t *p;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, 0, out))) return 0;
    wcsncat(out, L"\\" CFG_BANKS_DIR, MAX_PATH - wcslen(out) - 1);
    if (!create) return 1;
    /* Create each level after the ProgramData folder itself. */
    for (p = out + wcslen(out) - wcslen(CFG_BANKS_DIR); *p; p++) {
        if (*p == L'\\') {
            *p = 0;
            CreateDirectoryW(out, NULL);
            *p = L'\\';
        }
    }
    return CreateDirectoryW(out, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

/* ---- reading the settings ---------------------------------------------- */

static int read_str(HKEY root, REGSAM view, const wchar_t *name, wchar_t *out, DWORD cch)
{
    HKEY k;
    DWORD type, size = (cch - 1) * sizeof(wchar_t);
    int ok = 0;
    out[0] = 0;
    if (RegOpenKeyExW(root, CFG_SETTINGS, 0, KEY_READ | view, &k) != ERROR_SUCCESS) return 0;
    if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)out, &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        out[size / sizeof(wchar_t)] = 0;
        ok = out[0] != 0;
    } else {
        out[0] = 0;
    }
    RegCloseKey(k);
    return ok;
}

/* The same lookup as the driver: this user's value, then all users', then the default. */
static DWORD read_dword(const wchar_t *name, DWORD def, DWORD lo, DWORD hi)
{
    static const HKEY roots[2] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    static const REGSAM views[2] = { 0, KEY_WOW64_64KEY };
    int i;
    for (i = 0; i < 2; i++) {
        HKEY k;
        DWORD v, type, size = sizeof(v);
        LONG r;
        if (RegOpenKeyExW(roots[i], CFG_SETTINGS, 0, KEY_READ | views[i], &k) != ERROR_SUCCESS) continue;
        r = RegQueryValueExW(k, name, NULL, &type, (BYTE *)&v, &size);
        RegCloseKey(k);
        if (r == ERROR_SUCCESS && type == REG_DWORD && v >= lo && v <= hi) return v;
    }
    return def;
}

void cfg_read(cfg_settings *s)
{
    read_str(HKEY_CURRENT_USER, 0, L"Bank", s->user_bank, CFG_PATH_MAX);
    read_str(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, L"Bank", s->all_bank, CFG_PATH_MAX);
    s->reverb = read_dword(L"Reverb", 0, 0, 3);
    s->chorus = read_dword(L"Chorus", 0, 0, 3);
    s->latency = read_dword(L"Latency", 80, 20, 500);
}

void cfg_driver_status(cfg_status *st)
{
    target t[2];
    int i, j;
    memset(st, 0, sizeof(*st));
    st->targets = targets(t);
    for (i = 0; i < st->targets; i++) {
        HKEY k;
        st->wow[i] = t[i].wow;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVERS32, 0, KEY_READ | t[i].view, &k) != ERROR_SUCCESS) continue;
        for (j = 0; j <= 9 && !st->slot[i][0]; j++) {
            wchar_t name[16], data[MAX_PATH];
            DWORD type, size = sizeof(data) - sizeof(wchar_t);
            slot_name(j, name);
            if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)data, &size) == ERROR_SUCCESS && type == REG_SZ) {
                data[size / sizeof(wchar_t)] = 0;
                if (is_our_value(data)) wcscpy(st->slot[i], name);
            }
        }
        RegCloseKey(k);
    }
}

/* ---- changing the settings --------------------------------------------- */

int cfg_check_bank(const wchar_t *path, cfg_bank_info *info)
{
    HANDLE f;
    LARGE_INTEGER size;
    void *data = NULL;
    DWORD got = 0;
    ecw_bank *bank = NULL;
    char err[256] = "cannot read the file";

    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { cfg_error(path, GetLastError()); return 1; }
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < 0x10000000 &&
        (data = malloc((size_t)size.QuadPart)) != NULL && ReadFile(f, data, (DWORD)size.QuadPart, &got, NULL) &&
        got == (DWORD)size.QuadPart)
        ecw_open_memory(data, got, &bank, err, sizeof(err));
    free(data);
    CloseHandle(f);
    if (!bank) {
        cfg_log(1, L"%ls: %hs", path, err);
        return 1;
    }
    if (info) {
        const ecw_info *i = ecw_get_info(bank);
        info->file_size = i->file_size;
        info->v3 = (i->sample_offset & 3) == 0;
        info->instruments = i->instruments;
        info->samples = i->samples;
        info->patch_maps = i->patch_maps;
        info->drum_maps = i->drum_maps;
        memcpy(info->name, i->name, sizeof(info->name));
    }
    ecw_close(bank);
    return 0;
}

static LONG write_value(HKEY root, REGSAM view, const wchar_t *name, DWORD type, const void *data, DWORD size)
{
    HKEY k;
    LONG r = RegCreateKeyExW(root, CFG_SETTINGS, 0, NULL, 0, KEY_SET_VALUE | view, NULL, &k, NULL);
    if (r == ERROR_SUCCESS) {
        r = RegSetValueExW(k, name, 0, type, (const BYTE *)data, size);
        RegCloseKey(k);
    }
    return r;
}

int cfg_clear_user_bank(void)
{
    HKEY k;
    LONG r;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CFG_SETTINGS, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return 0;
    r = RegDeleteValueW(k, L"Bank");
    RegCloseKey(k);
    if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) { cfg_error(CFG_SETTINGS, (DWORD)r); return 1; }
    return 0;
}

int cfg_set_bank(const wchar_t *arg, int all_users)
{
    wchar_t full[MAX_PATH], dst[MAX_PATH];
    const wchar_t *name;
    HKEY k;
    LONG r;

    if (!GetFullPathNameW(arg, MAX_PATH, full, NULL)) { cfg_error(arg, GetLastError()); return 1; }
    if (cfg_check_bank(full, NULL)) return 1;

    if (!all_users) {
        r = write_value(HKEY_CURRENT_USER, 0, L"Bank", REG_SZ, full, (DWORD)((wcslen(full) + 1) * sizeof(wchar_t)));
        if (r != ERROR_SUCCESS) { cfg_error(CFG_SETTINGS, (DWORD)r); return 1; }
        cfg_log(0, L"Your bank = %ls", full);
        return 0;
    }

    /* All users: check administrator rights before copying anything. */
    r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, CFG_SETTINGS, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &k, NULL);
    if (r != ERROR_SUCCESS) {
        cfg_error(L"HKEY_LOCAL_MACHINE\\" CFG_SETTINGS, (DWORD)r);
        cfg_log(1, L"(setting the bank for all users needs administrator rights)");
        return 1;
    }
    RegCloseKey(k);
    if (!banks_dir(dst, 1)) { cfg_error(L"bank folder", GetLastError()); return 1; }
    name = wcsrchr(full, L'\\');
    name = name ? name + 1 : full;
    wcsncat(dst, L"\\", MAX_PATH - wcslen(dst) - 1);
    wcsncat(dst, name, MAX_PATH - wcslen(dst) - 1);
    if (_wcsicmp(full, dst) != 0) {
        /* A read-only copy (as from a CD) would block the next update: clear it. */
        SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
        if (!CopyFileW(full, dst, FALSE)) { cfg_error(dst, GetLastError()); return 1; }
        SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
        cfg_log(0, L"Copied to %ls", dst);
    }
    r = write_value(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, L"Bank", REG_SZ, dst, (DWORD)((wcslen(dst) + 1) * sizeof(wchar_t)));
    if (r != ERROR_SUCCESS) { cfg_error(L"HKEY_LOCAL_MACHINE\\" CFG_SETTINGS, (DWORD)r); return 1; }
    cfg_log(0, L"Bank for all users = %ls", dst);

    /* This user's own setting would override it: remove it. */
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CFG_SETTINGS, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        if (RegDeleteValueW(k, L"Bank") == ERROR_SUCCESS)
            cfg_log(0, L"Removed your own bank setting, so the all-users bank applies to you too.");
        RegCloseKey(k);
    }
    return 0;
}

/* Removes this user's values; the key stays, since the driver watches it. The
 * bank set for all users is not changed. */
int cfg_reset_user(void)
{
    static const wchar_t *names[4] = { L"Bank", L"Reverb", L"Chorus", L"Latency" };
    HKEY k;
    int i, failed = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CFG_SETTINGS, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return 0;
    for (i = 0; i < 4; i++) {
        LONG r = RegDeleteValueW(k, names[i]);
        if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) { cfg_error(CFG_SETTINGS, (DWORD)r); failed = 1; }
    }
    RegCloseKey(k);
    if (!failed) cfg_log(0, L"Your settings are back to the defaults.");
    return failed;
}

int cfg_set_dword(const wchar_t *name, DWORD v)
{
    LONG r = write_value(HKEY_CURRENT_USER, 0, name, REG_DWORD, &v, sizeof(v));
    if (r != ERROR_SUCCESS) { cfg_error(CFG_SETTINGS, (DWORD)r); return 1; }
    cfg_log(0, L"%ls = %lu", name, v);
    return 0;
}

/* ---- installing -------------------------------------------------------- */

int cfg_install(void)
{
    target t[2];
    int n = targets(t), i;
    wchar_t dir[MAX_PATH];
    exe_dir(dir, MAX_PATH);
    for (i = 0; i < n; i++) {
        wchar_t src[MAX_PATH], dst[MAX_PATH], name[16];
        HKEY k;
        LONG r;
        swprintf(src, MAX_PATH, L"%ls%ls", dir, t[i].dll);
        if (GetFileAttributesW(src) == INVALID_FILE_ATTRIBUTES) {
            cfg_log(1, L"%ls is missing; it must be next to this program", src);
            return 1;
        }
        if (!system_dir(&t[i], dst, MAX_PATH)) { cfg_error(L"system folder", GetLastError()); return 1; }
        wcsncat(dst, L"\\" DLL_NAME, MAX_PATH - wcslen(dst) - 1);
        if (!CopyFileW(src, dst, FALSE)) {
            cfg_error(dst, GetLastError());
            cfg_log(1, L"(run as administrator; if the driver is in use, close the programs using it)");
            return 1;
        }
        r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVERS32, 0, KEY_READ | KEY_SET_VALUE | t[i].view, &k);
        if (r != ERROR_SUCCESS) { cfg_error(L"Drivers32", (DWORD)r); return 1; }
        switch (find_slot(k, name)) {
        case 1:
            cfg_log(0, L"%ls: already registered as %ls", dst, name);
            break;
        case 0:
            r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)DLL_NAME, (DWORD)sizeof(DLL_NAME));
            if (r != ERROR_SUCCESS) { cfg_error(L"Drivers32", (DWORD)r); RegCloseKey(k); return 1; }
            cfg_log(0, L"%ls: registered as %ls", dst, name);
            break;
        default:
            cfg_log(1, L"No free MIDI driver slot (midi to midi9)");
            RegCloseKey(k);
            return 1;
        }
        RegCloseKey(k);
    }
    cfg_log(0, L"Installed. Programs list it as \"%ls\".", CFG_DEVICE_NAME);
    return 0;
}

/* Deletes a settings key and then its parents, if they are left empty (so
 * other programs under Software\Xlfdll stay). */
static void delete_key_chain(HKEY root, REGSAM view)
{
    static const wchar_t *keys[2] = { CFG_SETTINGS, L"Software\\Xlfdll" };
    int i;
    for (i = 0; i < 2; i++) {
        LONG r = RegDeleteKeyExW(root, keys[i], view, 0);
        if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) break;    /* not empty: keep it and its parents */
    }
}

/* Removes the all-users bank setting, the copied banks, and this user's settings. */
static int remove_settings(void)
{
    wchar_t dir[MAX_PATH], pattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int failed = 0;

    delete_key_chain(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY);
    delete_key_chain(HKEY_CURRENT_USER, 0);
    if (!banks_dir(dir, 0)) return 0;
    swprintf(pattern, MAX_PATH, L"%ls\\*", dir);
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t path[MAX_PATH];
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            swprintf(path, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
            SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
            if (DeleteFileW(path)) cfg_log(0, L"Deleted %ls", path);
            else { cfg_error(path, GetLastError()); failed = 1; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    /* Remove the folders if empty, from the inside out. */
    while (RemoveDirectoryW(dir)) {
        wchar_t *slash = wcsrchr(dir, L'\\');
        if (!slash || wcsstr(dir, L"\\Xlfdll") == NULL) break;
        if (_wcsicmp(slash + 1, L"Xlfdll") == 0) break;
        *slash = 0;
    }
    return failed;
}

int cfg_uninstall(void)
{
    target t[2];
    int n = targets(t), i, j, failed = 0;
    for (i = 0; i < n; i++) {
        wchar_t path[MAX_PATH];
        HKEY k;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DRIVERS32, 0, KEY_READ | KEY_SET_VALUE | t[i].view, &k) == ERROR_SUCCESS) {
            for (j = 0; j <= 9; j++) {
                wchar_t name[16], data[MAX_PATH];
                DWORD type, size = sizeof(data) - sizeof(wchar_t);
                slot_name(j, name);
                if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)data, &size) == ERROR_SUCCESS && type == REG_SZ) {
                    data[size / sizeof(wchar_t)] = 0;
                    if (is_our_value(data)) {
                        LONG r = RegDeleteValueW(k, name);
                        if (r == ERROR_SUCCESS) cfg_log(0, L"Unregistered %ls", name);
                        else { cfg_error(L"Drivers32", (DWORD)r); failed = 1; }
                    }
                }
            }
            RegCloseKey(k);
        }
        if (system_dir(&t[i], path, MAX_PATH)) {
            wcsncat(path, L"\\" DLL_NAME, MAX_PATH - wcslen(path) - 1);
            if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
                if (DeleteFileW(path)) {
                    cfg_log(0, L"Deleted %ls", path);
                } else if (MoveFileExW(path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)) {
                    cfg_log(0, L"%ls is in use; it will be deleted at the next restart", path);
                } else {
                    cfg_error(path, GetLastError());
                    failed = 1;
                }
            }
        }
    }
    failed |= remove_settings();
    return failed;
}

/* ---- testing ----------------------------------------------------------- */

int cfg_test(void)
{
    UINT i, n = midiOutGetNumDevs(), dev = (UINT)-1;
    HMIDIOUT h;
    static const int scale[] = { 60, 62, 64, 65, 67, 69, 71, 72 };
    for (i = 0; i < n; i++) {
        MIDIOUTCAPSW caps;
        if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR && wcscmp(caps.szPname, CFG_DEVICE_NAME) == 0)
            dev = i;
    }
    if (dev == (UINT)-1) {
        cfg_log(1, L"\"%ls\" is not among the MIDI output devices; is it installed?", CFG_DEVICE_NAME);
        return 1;
    }
    if (midiOutOpen(&h, dev, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        cfg_log(1, L"Cannot open the device. Is the bank setting correct?");
        return 1;
    }
    cfg_log(0, L"Playing a scale on device %u...", dev);
    midiOutShortMsg(h, 0x00C0);    /* piano */
    for (i = 0; i < 8; i++) {
        midiOutShortMsg(h, 0x90 | (scale[i] << 8) | (100 << 16));
        Sleep(250);
        midiOutShortMsg(h, 0x80 | (scale[i] << 8));
    }
    Sleep(1000);
    midiOutClose(h);
    return 0;
}
