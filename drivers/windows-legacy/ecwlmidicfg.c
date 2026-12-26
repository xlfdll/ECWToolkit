/*
 * ecwlmidicfg - installs and configures the legacy build of the ECW MIDI driver for
 * older Windows NT (3.1 to XP). Console program, built without the C runtime
 * like the driver (see minicrt.c), using only functions Windows NT 3.1 has.
 *
 * The driver is registered through the [drivers32] section of system.ini,
 * which Windows NT maps to HKLM\Software\Microsoft\Windows NT\CurrentVersion\
 * Drivers32, so the same call works on every version. A bank copied for all
 * users goes to %SystemRoot%\System32\Xlfdll\ECWToolkit\Banks.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdlib.h>     /* malloc and friends: minicrt.c */
#include <string.h>

#include "ecw.h"

#define BANNER       L"ecwlmidicfg - Install and Configure the ECW MIDI Driver for Older Windows\r\n" \
                     L"Version 1.0\r\n" \
                     L"(C) 2026 Xlfdll Workstation\r\n"
#define DLL_NAME     L"ecwmidi.dll"
#define DEVICE_NAME  L"ECW Synth (AudioPCI)"
#define SETTINGS     L"Software\\Xlfdll\\ECWMidi"
#define DEFAULT_BANK L"%SystemRoot%\\System32\\drivers\\EAPCI2M.ECW"
#define BANKS_DIR    L"Xlfdll\\ECWToolkit\\Banks"    /* under the system directory */
#define PATH_MAX_W   520

/* ---- output -------------------------------------------------------------- */

static void out_text(int error, const wchar_t *s)
{
    HANDLE h = GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    DWORD n = (DWORD)lstrlenW(s), done;
    if (h == INVALID_HANDLE_VALUE || !h) return;
    if (!WriteConsoleW(h, s, n, &done, NULL)) {
        /* Redirected: write in the console's code page. */
        char buf[2048];
        int len = WideCharToMultiByte(GetConsoleOutputCP(), 0, s, (int)n, buf, sizeof(buf), NULL, NULL);
        if (len > 0) WriteFile(h, buf, (DWORD)len, &done, NULL);
    }
}

/* Prints a formatted line (wsprintfW: %s is a wide string, %hs a narrow one). */
static void say(int error, const wchar_t *fmt, ...)
{
    wchar_t buf[1100];
    va_list ap;
    va_start(ap, fmt);
    if (error) out_text(1, L"ecwlmidicfg: ");
    wvsprintfW(buf, fmt, ap);
    va_end(ap);
    out_text(error, buf);
    out_text(error, L"\r\n");
}

static void say_error(const wchar_t *what, DWORD code)
{
    wchar_t msg[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, msg, 512, NULL);
    while (n && (msg[n - 1] == L'\r' || msg[n - 1] == L'\n' || msg[n - 1] == L' ' || msg[n - 1] == L'.')) msg[--n] = 0;
    if (!n) wsprintfW(msg, L"error %lu", code);
    say(1, L"%s: %s", what, msg);
    if (code == ERROR_ACCESS_DENIED) say(1, L"(this needs an administrator account)");
    else if (code == ERROR_SHARING_VIOLATION) say(1, L"(the driver is in use: close the programs playing MIDI)");
}

/* ---- small helpers -------------------------------------------------------- */

static void path_join(wchar_t *out, const wchar_t *dir, const wchar_t *name)
{
    int n;
    lstrcpyW(out, dir);
    n = lstrlenW(out);
    if (n && out[n - 1] != L'\\') lstrcatW(out, L"\\");
    lstrcatW(out, name);
}

static const wchar_t *file_part(const wchar_t *p)
{
    const wchar_t *f = p;
    for (; *p; p++) if (*p == L'\\' || *p == L'/' || *p == L':') f = p + 1;
    return f;
}

static int parse_uint(const wchar_t *s, DWORD *v)
{
    DWORD r = 0;
    if (!*s) return 0;
    for (; *s; s++) {
        if (*s < L'0' || *s > L'9' || r > 100000) return 0;
        r = r * 10 + (DWORD)(*s - L'0');
    }
    *v = r;
    return 1;
}

/* Splits the command line the usual way (quotes group, backslashes kept). */
static int split_args(wchar_t *cmd, wchar_t **argv, int max)
{
    int argc = 0;
    wchar_t *src = cmd, *dst = cmd;
    while (*src) {
        int quoted = 0;
        while (*src == L' ' || *src == L'\t') src++;
        if (!*src) break;
        if (argc < max) argv[argc++] = dst;
        while (*src && (quoted || (*src != L' ' && *src != L'\t'))) {
            if (*src == L'"') { quoted = !quoted; src++; continue; }
            *dst++ = *src++;
        }
        if (*src) src++;
        *dst++ = 0;
    }
    return argc;
}

/* ---- settings ------------------------------------------------------------- */

static int read_dword(HKEY root, const wchar_t *name, DWORD *v)
{
    HKEY k;
    DWORD type, size = sizeof(*v);
    LONG r;
    if (RegOpenKeyExW(root, SETTINGS, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    r = RegQueryValueExW(k, name, NULL, &type, (BYTE *)v, &size);
    RegCloseKey(k);
    return r == ERROR_SUCCESS && type == REG_DWORD;
}

static int read_str(HKEY root, const wchar_t *name, wchar_t *out, DWORD cch)
{
    HKEY k;
    DWORD type, size = (cch - 1) * sizeof(wchar_t);
    LONG r;
    out[0] = 0;
    if (RegOpenKeyExW(root, SETTINGS, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    r = RegQueryValueExW(k, name, NULL, &type, (BYTE *)out, &size);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) { out[0] = 0; return 0; }
    out[size / sizeof(wchar_t)] = 0;
    return out[0] != 0;
}

static int write_value(HKEY root, const wchar_t *name, DWORD type, const void *data, DWORD size)
{
    HKEY k;
    DWORD disp;
    LONG r = RegCreateKeyExW(root, SETTINGS, 0, NULL, 0, KEY_WRITE, NULL, &k, &disp);
    if (r == ERROR_SUCCESS) {
        r = RegSetValueExW(k, name, 0, type, (const BYTE *)data, size);
        RegCloseKey(k);
    }
    if (r != ERROR_SUCCESS) {
        say_error(root == HKEY_LOCAL_MACHINE ? L"HKEY_LOCAL_MACHINE\\" SETTINGS : L"HKEY_CURRENT_USER\\" SETTINGS, (DWORD)r);
        return 1;
    }
    return 0;
}

static void delete_value(HKEY root, const wchar_t *name)
{
    HKEY k;
    if (RegOpenKeyExW(root, SETTINGS, 0, KEY_WRITE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, name);
    RegCloseKey(k);
}

/* Deletes a key if it has no values and no subkeys. */
static int delete_if_empty(HKEY root, const wchar_t *path)
{
    HKEY k;
    DWORD subkeys = 1, values = 1;
    if (RegOpenKeyExW(root, path, 0, KEY_READ, &k) != ERROR_SUCCESS) return 1;    /* gone already */
    RegQueryInfoKeyW(k, NULL, NULL, NULL, &subkeys, NULL, NULL, &values, NULL, NULL, NULL, NULL);
    RegCloseKey(k);
    if (subkeys || values) return 0;
    return RegDeleteKeyW(root, path) == ERROR_SUCCESS;
}

/* Removes the settings key, then Software\Xlfdll if nothing else is in it. */
static void remove_settings(HKEY root)
{
    HKEY k;
    if (RegOpenKeyExW(root, SETTINGS, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, L"Bank");
        RegDeleteValueW(k, L"Reverb");
        RegDeleteValueW(k, L"Chorus");
        RegDeleteValueW(k, L"Latency");
        RegCloseKey(k);
    }
    if (delete_if_empty(root, SETTINGS))
        delete_if_empty(root, L"Software\\Xlfdll");
}

/* ---- banks ----------------------------------------------------------------- */

static void banks_dir(wchar_t *out)
{
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    path_join(out, sys, BANKS_DIR);
}

static int check_bank(const wchar_t *path, int quiet)
{
    HANDLE f;
    DWORD size, got = 0;
    void *data = NULL;
    ecw_bank *bank = NULL;
    char err[256];
    lstrcpyA(err, "cannot read the file");
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { if (!quiet) say_error(path, GetLastError()); return 1; }
    size = GetFileSize(f, NULL);
    if (size != 0xFFFFFFFF && size > 0 && size < 0x10000000 && (data = malloc(size)) != NULL &&
        ReadFile(f, data, size, &got, NULL) && got == size)
        ecw_open_memory(data, got, &bank, err, sizeof(err));
    free(data);
    CloseHandle(f);
    if (!bank) {
        if (!quiet) say(1, L"%s: %hs", path, err);
        return 1;
    }
    if (!quiet) {
        const ecw_info *i = ecw_get_info(bank);
        char name[sizeof(i->name) + 1];
        memcpy(name, i->name, sizeof(i->name));
        name[sizeof(i->name)] = 0;
        say(0, L"  %hs", name);
        say(0, L"  %lu KB, %s layout, %u instruments, %u samples, %u program maps, %u drum kits",
            (unsigned long)(i->file_size / 1024), (i->sample_offset & 3) == 0 ? L"v3" : L"v2",
            (unsigned)i->instruments, (unsigned)i->samples, (unsigned)i->patch_maps, (unsigned)i->drum_maps);
    }
    ecw_close(bank);
    return 0;
}

static int make_dirs(const wchar_t *path)
{
    wchar_t p[PATH_MAX_W];
    int i;
    lstrcpyW(p, path);
    for (i = 3; p[i]; i++) {
        if (p[i] != L'\\') continue;
        p[i] = 0;
        CreateDirectoryW(p, NULL);
        p[i] = L'\\';
    }
    if (!CreateDirectoryW(p, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        say_error(p, GetLastError());
        return 1;
    }
    return 0;
}

static int cmd_bank(const wchar_t *arg, int copy)
{
    wchar_t full[PATH_MAX_W], *fp;
    if (!GetFullPathNameW(arg, PATH_MAX_W, full, &fp)) { say_error(arg, GetLastError()); return 1; }
    say(0, L"%s", full);
    if (check_bank(full, 0)) return 1;
    if (copy) {
        wchar_t dir[PATH_MAX_W], dest[PATH_MAX_W];
        DWORD attr;
        banks_dir(dir);
        if (make_dirs(dir)) return 1;
        path_join(dest, dir, file_part(full));
        if (lstrcmpiW(dest, full) != 0) {
            attr = GetFileAttributesW(dest);
            if (attr != 0xFFFFFFFF && (attr & FILE_ATTRIBUTE_READONLY))
                SetFileAttributesW(dest, attr & ~FILE_ATTRIBUTE_READONLY);
            if (!CopyFileW(full, dest, FALSE)) { say_error(dest, GetLastError()); return 1; }
            attr = GetFileAttributesW(dest);    /* copies from a CD keep the read-only flag */
            if (attr != 0xFFFFFFFF && (attr & FILE_ATTRIBUTE_READONLY))
                SetFileAttributesW(dest, attr & ~FILE_ATTRIBUTE_READONLY);
        }
        if (write_value(HKEY_LOCAL_MACHINE, L"Bank", REG_SZ, dest, (DWORD)(lstrlenW(dest) + 1) * sizeof(wchar_t)))
            return 1;
        delete_value(HKEY_CURRENT_USER, L"Bank");
        say(0, L"Copied to %s; this bank is now used for all users.", dest);
        return 0;
    }
    if (write_value(HKEY_CURRENT_USER, L"Bank", REG_SZ, full, (DWORD)(lstrlenW(full) + 1) * sizeof(wchar_t)))
        return 1;
    say(0, L"This bank is now used for you. Keep the file where it is: the driver reads it from there.");
    return 0;
}

/* ---- the driver registration ---------------------------------------------- */

/* Finds the [drivers32] entry naming the driver, or a free one. */
static int find_slot(wchar_t *ours, wchar_t *free_slot)
{
    int i;
    ours[0] = free_slot[0] = 0;
    for (i = 0; i < 10; i++) {
        wchar_t key[8], val[MAX_PATH];
        if (i == 0) lstrcpyW(key, L"midi"); else wsprintfW(key, L"midi%d", i);
        GetPrivateProfileStringW(L"drivers32", key, L"", val, MAX_PATH, L"system.ini");
        if (!val[0]) { if (!free_slot[0]) lstrcpyW(free_slot, key); }
        else if (lstrcmpiW(file_part(val), DLL_NAME) == 0 && !ours[0]) lstrcpyW(ours, key);
    }
    return ours[0] != 0;
}

static int cmd_install(void)
{
    wchar_t self[MAX_PATH], src[MAX_PATH], sys[MAX_PATH], dest[MAX_PATH], ours[8], slot[8];
#pragma warning(suppress: 4996)    /* GetVersion: the only version call NT 3.1 has */
    DWORD ver = GetVersion();
    if ((ver & 0xFF) >= 6) {
        /* Same file name as the current driver: don't replace it on Vista and later. */
        say(1, L"this is the driver for Windows NT 3.1 to XP; on Windows Vista and later, use the current driver (drivers/windows)");
        return 1;
    }
    GetModuleFileNameW(NULL, self, MAX_PATH);
    lstrcpyW(src, self);
    *(wchar_t *)file_part(src) = 0;
    lstrcatW(src, DLL_NAME);
    GetSystemDirectoryW(sys, MAX_PATH);
    path_join(dest, sys, DLL_NAME);
    if (GetFileAttributesW(src) == 0xFFFFFFFF) { say_error(src, GetLastError()); return 1; }
    if (lstrcmpiW(src, dest) != 0 && !CopyFileW(src, dest, FALSE)) { say_error(dest, GetLastError()); return 1; }
    say(0, L"Copied %s to %s.", DLL_NAME, sys);
    if (find_slot(ours, slot)) {
        say(0, L"Already registered as %s.", ours);
    } else {
        if (!slot[0]) { say(1, L"no free MIDI driver entry (midi to midi9 are all used)"); return 1; }
        if (!WritePrivateProfileStringW(L"drivers32", slot, DLL_NAME, L"system.ini")) {
            say_error(L"[drivers32]", GetLastError());
            return 1;
        }
        say(0, L"Registered as %s.", slot);
    }
    say(0, L"\"%s\" is installed. Programs started from now on can use it.", DEVICE_NAME);
    return 0;
}

static void delete_banks(void)
{
    wchar_t dir[PATH_MAX_W], pat[PATH_MAX_W], file[PATH_MAX_W], sys[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    banks_dir(dir);
    path_join(pat, dir, L"*.*");
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            path_join(file, dir, fd.cFileName);
            SetFileAttributesW(file, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(file);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);    /* only when empty */
    GetSystemDirectoryW(sys, MAX_PATH);
    path_join(dir, sys, L"Xlfdll\\ECWToolkit");
    if (RemoveDirectoryW(dir)) {
        path_join(dir, sys, L"Xlfdll");
        RemoveDirectoryW(dir);
    }
}

static int cmd_uninstall(void)
{
    wchar_t sys[MAX_PATH], dll[MAX_PATH], ours[8], slot[8];
    int rc = 0;
    while (find_slot(ours, slot)) {
        if (!WritePrivateProfileStringW(L"drivers32", ours, NULL, L"system.ini")) {
            say_error(L"[drivers32]", GetLastError());
            return 1;
        }
        say(0, L"Removed the %s entry.", ours);
    }
    GetSystemDirectoryW(sys, MAX_PATH);
    path_join(dll, sys, DLL_NAME);
    if (GetFileAttributesW(dll) != 0xFFFFFFFF && !DeleteFileW(dll)) {
        if (MoveFileExW(dll, NULL, MOVEFILE_DELAY_UNTIL_REBOOT)) say(0, L"%s is in use; it is deleted when Windows restarts.", dll);
        else { say_error(dll, GetLastError()); rc = 1; }
    }
    delete_banks();
    remove_settings(HKEY_LOCAL_MACHINE);
    remove_settings(HKEY_CURRENT_USER);
    if (!rc) say(0, L"Uninstalled.");
    return rc;
}

/* ---- show, test, reset ----------------------------------------------------- */

static DWORD effective(const wchar_t *name, DWORD def, DWORD lo, DWORD hi)
{
    DWORD v;
    if (read_dword(HKEY_CURRENT_USER, name, &v) && v >= lo && v <= hi) return v;
    if (read_dword(HKEY_LOCAL_MACHINE, name, &v) && v >= lo && v <= hi) return v;
    return def;
}

static int cmd_show(void)
{
    wchar_t ours[8], slot[8], sys[MAX_PATH], dll[MAX_PATH], raw[PATH_MAX_W], bank[PATH_MAX_W];
    const wchar_t *source;
    GetSystemDirectoryW(sys, MAX_PATH);
    path_join(dll, sys, DLL_NAME);
    if (find_slot(ours, slot))
        say(0, L"Driver:   registered as %s%s", ours, GetFileAttributesW(dll) == 0xFFFFFFFF ? L", but " DLL_NAME L" is missing" : L"");
    else
        say(0, L"Driver:   not installed");

    if (read_str(HKEY_CURRENT_USER, L"Bank", raw, PATH_MAX_W)) source = L"your setting";
    else if (read_str(HKEY_LOCAL_MACHINE, L"Bank", raw, PATH_MAX_W)) source = L"for all users";
    else { lstrcpyW(raw, DEFAULT_BANK); source = L"the default"; }
    if (!ExpandEnvironmentStringsW(raw, bank, PATH_MAX_W)) lstrcpyW(bank, raw);
    say(0, L"Bank:     %s (%s)", bank, source);
    if (check_bank(bank, 0)) say(0, L"          (the driver cannot use this bank)");
    say(0, L"Reverb:   %lu", effective(L"Reverb", 0, 0, 3));
    say(0, L"Chorus:   %lu", effective(L"Chorus", 0, 0, 3));
    say(0, L"Latency:  %lu ms", effective(L"Latency", 150, 40, 1000));
    return 0;
}

static int cmd_test(void)
{
    UINT i, n = midiOutGetNumDevs(), dev = (UINT)-1;
    HMIDIOUT h;
    static const int scale[] = { 60, 62, 64, 65, 67, 69, 71, 72 };
    for (i = 0; i < n; i++) {
        MIDIOUTCAPSW caps;
        if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR && lstrcmpW(caps.szPname, DEVICE_NAME) == 0)
            dev = i;
    }
    if (dev == (UINT)-1) {
        say(1, L"\"%s\" is not among the MIDI output devices; is it installed?", DEVICE_NAME);
        return 1;
    }
    if (midiOutOpen(&h, dev, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        say(1, L"cannot open the device; is the bank setting correct? (see ecwlmidicfg show)");
        return 1;
    }
    say(0, L"Playing a scale on MIDI device %u...", dev);
    midiOutShortMsg(h, 0x00C0);    /* piano */
    for (i = 0; i < 8; i++) {
        midiOutShortMsg(h, 0x90 | (scale[i] << 8) | (100 << 16));
        Sleep(300);
        midiOutShortMsg(h, 0x80 | (scale[i] << 8));
    }
    Sleep(1000);
    midiOutClose(h);
    return 0;
}

static int cmd_reset(void)
{
    delete_value(HKEY_CURRENT_USER, L"Bank");
    delete_value(HKEY_CURRENT_USER, L"Reverb");
    delete_value(HKEY_CURRENT_USER, L"Chorus");
    delete_value(HKEY_CURRENT_USER, L"Latency");
    say(0, L"Your settings are back to the defaults.");
    return 0;
}

static int cmd_value(const wchar_t *name, const wchar_t *arg, DWORD lo, DWORD hi)
{
    DWORD v;
    if (!parse_uint(arg, &v) || v < lo || v > hi) {
        say(1, L"%s must be %lu to %lu", name, lo, hi);
        return 2;
    }
    if (write_value(HKEY_CURRENT_USER, name, REG_DWORD, &v, sizeof(v))) return 1;
    say(0, L"%s set to %lu.", name, v);
    return 0;
}

/* ---- main ----------------------------------------------------------------- */

static void usage(void)
{
    out_text(0, BANNER L"\r\n"
        L"usage:\r\n"
        L"  ecwlmidicfg install               copy " DLL_NAME L" to the system directory and register it\r\n"
        L"  ecwlmidicfg uninstall             remove the driver, its settings and copied banks\r\n"
        L"  ecwlmidicfg show                  the driver's state and the settings in use\r\n"
        L"  ecwlmidicfg test                  play a scale through the driver\r\n"
        L"  ecwlmidicfg bank PATH             use this .ECW bank (for you)\r\n"
        L"  ecwlmidicfg bank /copy PATH       copy the bank to the system directory, for all users\r\n"
        L"  ecwlmidicfg reverb 0-3            synth reverb (0 = off)\r\n"
        L"  ecwlmidicfg chorus 0-3            synth chorus (0 = off)\r\n"
        L"  ecwlmidicfg latency 40-1000       output buffering in milliseconds (default 150)\r\n"
        L"  ecwlmidicfg reset                 remove your settings (the all-users bank stays)\r\n"
        L"\r\n"
        L"install, uninstall and bank /copy need an administrator account.\r\n"
        L"Changes apply to music that is already playing within about a second.\r\n");
}

static int run(int argc, wchar_t **argv)
{
    const wchar_t *c;
    if (argc < 2) { usage(); return 0; }
    c = argv[1];
    if (!lstrcmpiW(c, L"install") && argc == 2) return cmd_install();
    if (!lstrcmpiW(c, L"uninstall") && argc == 2) return cmd_uninstall();
    if (!lstrcmpiW(c, L"show") && argc == 2) return cmd_show();
    if (!lstrcmpiW(c, L"test") && argc == 2) return cmd_test();
    if (!lstrcmpiW(c, L"reset") && argc == 2) return cmd_reset();
    if (!lstrcmpiW(c, L"bank") && argc == 3) return cmd_bank(argv[2], 0);
    if (!lstrcmpiW(c, L"bank") && argc == 4 && (!lstrcmpiW(argv[2], L"/copy") || !lstrcmpiW(argv[2], L"--copy")))
        return cmd_bank(argv[3], 1);
    if (!lstrcmpiW(c, L"reverb") && argc == 3) return cmd_value(L"Reverb", argv[2], 0, 3);
    if (!lstrcmpiW(c, L"chorus") && argc == 3) return cmd_value(L"Chorus", argv[2], 0, 3);
    if (!lstrcmpiW(c, L"latency") && argc == 3) return cmd_value(L"Latency", argv[2], 40, 1000);
    if (!lstrcmpiW(c, L"/?") || !lstrcmpiW(c, L"-h") || !lstrcmpiW(c, L"--help") || !lstrcmpiW(c, L"help")) {
        usage();
        return 0;
    }
    usage();
    return 2;
}

/* The program's entry point (there is no C runtime to call main). */
void __cdecl start(void)
{
    static wchar_t cmd[2048];
    wchar_t *argv[16];
    int argc;
    lstrcpynW(cmd, GetCommandLineW(), 2048);
    argc = split_args(cmd, argv, 16);
    ExitProcess((UINT)run(argc, argv));
}
