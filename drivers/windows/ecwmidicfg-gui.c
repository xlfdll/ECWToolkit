/*
 * ecwmidicfg-gui - configures the ecwmidi MIDI driver in a dialog: bank,
 * reverb, chorus, latency, install and uninstall. The work is done in
 * cfgcore.c, shared with the command-line ecwmidicfg.
 *
 * Settings apply as they are changed; the driver picks them up while it
 * plays. The program runs as the user. Install, uninstall and copying a bank
 * for all users need administrator rights: for those it starts itself again
 * elevated, with /elevated ACTION [PATH], and waits for it.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "cfgcore.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "ecwmidicfg-gui.h"
#include "version.h"

#define APP_TITLE   L"ECW MIDI Driver Settings"
#define WM_TEST_DONE (WM_APP + 1)
#define LOG_MAX     8192

static const wchar_t BANNER[] =
    L"ecwmidicfg-gui - Configure the ECW MIDI Driver\n"
    L"Version " TEXT(ECW_TOOLS_VERSION) L"\n"
    TEXT(ECW_TOOLS_COPYRIGHT);

/* ---- collecting cfgcore's messages ------------------------------------- */

/* Each thread collects the messages of the operation it runs. */
typedef struct {
    wchar_t text[LOG_MAX];
    int     errors;
} log_buf;

static __declspec(thread) log_buf *t_log;

static void gui_log(int error, const wchar_t *text)
{
    log_buf *b = t_log;
    size_t n;
    if (!b) return;
    n = wcslen(b->text);
    if (n + wcslen(text) + 2 >= LOG_MAX) return;
    if (n) b->text[n++] = L'\n';
    wcscpy(b->text + n, text);
    if (error) b->errors++;
}

static void log_begin(log_buf *b) { b->text[0] = 0; b->errors = 0; t_log = b; }
static void log_end(void) { t_log = NULL; }

/* Shows the messages of a failed operation, or of a successful one if wanted. */
static void log_show(HWND owner, const log_buf *b, int show_success)
{
    if (b->errors) MessageBoxW(owner, b->text[0] ? b->text : L"The operation failed.", APP_TITLE, MB_OK | MB_ICONERROR);
    else if (show_success && b->text[0]) MessageBoxW(owner, b->text, APP_TITLE, MB_OK | MB_ICONINFORMATION);
}

/* ---- administrator rights ---------------------------------------------- */

static int is_elevated(void)
{
    HANDLE token;
    TOKEN_ELEVATION e;
    DWORD size;
    int r = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if (GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size)) r = e.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return r;
}

/* Runs one action: here if already elevated, otherwise in an elevated copy of
 * this program. Returns 0 on success, -1 if the user declined. */
static int run_admin(HWND dlg, const wchar_t *action, const wchar_t *path)
{
    wchar_t exe[MAX_PATH], params[MAX_PATH * 2 + 64];
    SHELLEXECUTEINFOW sei;
    DWORD code = 1;

    if (is_elevated()) {
        log_buf *b = (log_buf *)calloc(1, sizeof(*b));
        int r;
        if (!b) return 1;
        log_begin(b);
        if (!wcscmp(action, L"install")) r = cfg_install();
        else if (!wcscmp(action, L"uninstall")) r = cfg_uninstall();
        else r = cfg_set_bank(path, 1);
        log_end();
        log_show(dlg, b, 1);
        free(b);
        return r;
    }

    GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (path) swprintf(params, sizeof(params) / sizeof(params[0]), L"/elevated %ls \"%ls\"", action, path);
    else swprintf(params, sizeof(params) / sizeof(params[0]), L"/elevated %ls", action);
    memset(&sei, 0, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = dlg;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = params;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        if (GetLastError() == ERROR_CANCELLED) return -1;
        {
            log_buf b;
            log_begin(&b);
            cfg_error(L"Cannot start with administrator rights", GetLastError());
            log_end();
            log_show(dlg, &b, 0);
        }
        return 1;
    }
    if (!sei.hProcess) return 1;
    /* Wait, keeping this window painted; the elevated copy shows its own messages. */
    EnableWindow(dlg, FALSE);
    for (;;) {
        DWORD w = MsgWaitForMultipleObjects(1, &sei.hProcess, FALSE, INFINITE, QS_ALLINPUT);
        MSG msg;
        if (w == WAIT_OBJECT_0) break;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(dlg, TRUE);
    SetForegroundWindow(dlg);
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return (int)code;
}

/* The elevated copy: does the action, shows the result, exits with its status. */
static int elevated_main(int argc, wchar_t **argv)
{
    static log_buf b;
    int r = 2;
    log_begin(&b);
    if (argc >= 3 && !wcscmp(argv[2], L"install")) r = cfg_install();
    else if (argc >= 3 && !wcscmp(argv[2], L"uninstall")) r = cfg_uninstall();
    else if (argc >= 4 && !wcscmp(argv[2], L"copy")) r = cfg_set_bank(argv[3], 1);
    else cfg_log(1, L"Unknown action.");
    log_end();
    log_show(NULL, &b, 1);
    return r;
}

/* ---- the dialog -------------------------------------------------------- */

static int g_filling;    /* set while the dialog fills in controls, so changes are not saved */

static void set_text(HWND dlg, int id, const wchar_t *text) { SetDlgItemTextW(dlg, id, text); }

static void fill_bank(HWND dlg, const cfg_settings *s)
{
    wchar_t path[CFG_PATH_MAX], info[512];
    const wchar_t *source;
    cfg_bank_info bi;
    log_buf *b = (log_buf *)calloc(1, sizeof(*b));

    if (s->user_bank[0]) {
        cfg_expand(s->user_bank, path, CFG_PATH_MAX);
        source = s->all_bank[0] ? L"Your own setting (it overrides the bank set for all users)"
                                : L"Your own setting";
    } else if (s->all_bank[0]) {
        cfg_expand(s->all_bank, path, CFG_PATH_MAX);
        source = L"Set for all users";
    } else {
        cfg_expand(CFG_DEFAULT_BANK, path, CFG_PATH_MAX);
        source = L"Default (where Creative's AudioPCI driver installs its bank)";
    }
    set_text(dlg, IDC_BANK, path);
    set_text(dlg, IDC_BANK_SOURCE, source);

    if (b) log_begin(b);
    if (cfg_check_bank(path, &bi) == 0) {
        swprintf(info, 512, L"%hs\n%.1f MB, %ls layout, %u instruments, %u samples, %u program maps, %u drum kits",
                 bi.name[0] ? bi.name : "(no name)", bi.file_size / 1048576.0, bi.v3 ? L"v3" : L"v2",
                 bi.instruments, bi.samples, bi.patch_maps, bi.drum_maps);
    } else {
        swprintf(info, 512, L"Cannot be loaded: %ls", b && b->text[0] ? b->text : L"unknown error");
    }
    log_end();
    free(b);
    set_text(dlg, IDC_BANK_INFO, info);

    set_text(dlg, IDC_CLEAR, s->all_bank[0] ? L"Use the &All-Users Bank" : L"Use &Default");
    EnableWindow(GetDlgItem(dlg, IDC_CLEAR), s->user_bank[0] != 0);
}

static void fill_status(HWND dlg)
{
    cfg_status st;
    wchar_t text[256];
    int i, any = 0, all = 1;
    cfg_driver_status(&st);
    for (i = 0; i < st.targets; i++) {
        if (st.slot[i][0]) any = 1;
        else all = 0;
    }
    if (!any) {
        wcscpy(text, L"Not installed.");
    } else if (st.targets == 2) {
        swprintf(text, 256, L"Installed as \"" CFG_DEVICE_NAME L"\".\n64-bit programs: %ls    32-bit programs: %ls",
                 st.slot[0][0] ? st.slot[0] : L"not registered", st.slot[1][0] ? st.slot[1] : L"not registered");
    } else {
        swprintf(text, 256, L"Installed as \"" CFG_DEVICE_NAME L"\" (%ls).", st.slot[0]);
    }
    if (any && !all) wcsncat(text, L"\nPartly installed: choose Install to finish.", 255 - wcslen(text));
    set_text(dlg, IDC_STATUS, text);
    EnableWindow(GetDlgItem(dlg, IDC_UNINSTALL), any);
    EnableWindow(GetDlgItem(dlg, IDC_TEST), any);
    set_text(dlg, IDC_INSTALL, any ? L"Re&install" : L"&Install");
}

static void refresh(HWND dlg)
{
    cfg_settings s;
    cfg_read(&s);
    g_filling = 1;
    fill_bank(dlg, &s);
    SendDlgItemMessageW(dlg, IDC_REVERB, CB_SETCURSEL, s.reverb, 0);
    SendDlgItemMessageW(dlg, IDC_CHORUS, CB_SETCURSEL, s.chorus, 0);
    SendDlgItemMessageW(dlg, IDC_LATENCY_SPIN, UDM_SETPOS32, 0, (LPARAM)s.latency);
    g_filling = 0;
    fill_status(dlg);
}

/* Saves a value from the dialog; shows an error if it cannot. */
static void save_dword(HWND dlg, const wchar_t *name, DWORD v)
{
    log_buf b;
    if (g_filling) return;
    log_begin(&b);
    cfg_set_dword(name, v);
    log_end();
    log_show(dlg, &b, 0);
}

static void save_latency(HWND dlg)
{
    BOOL ok;
    UINT v = GetDlgItemInt(dlg, IDC_LATENCY, &ok, FALSE);
    cfg_settings s;
    if (g_filling) return;
    if (!ok) v = 80;
    if (v < 20) v = 20;
    if (v > 500) v = 500;
    cfg_read(&s);
    g_filling = 1;
    SendDlgItemMessageW(dlg, IDC_LATENCY_SPIN, UDM_SETPOS32, 0, (LPARAM)v);
    g_filling = 0;
    if (v != s.latency) save_dword(dlg, L"Latency", v);
}

static int pick_bank(HWND dlg, wchar_t *path, const wchar_t *title)
{
    OPENFILENAMEW ofn;
    wchar_t current[CFG_PATH_MAX];
    GetDlgItemTextW(dlg, IDC_BANK, current, CFG_PATH_MAX);
    wcsncpy(path, current, MAX_PATH - 1);
    path[MAX_PATH - 1] = 0;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = dlg;
    ofn.lpstrFilter = L"ECW wavetable banks (*.ecw)\0*.ecw\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_DONTADDTORECENT;
    return GetOpenFileNameW(&ofn);
}

static DWORD WINAPI test_thread(LPVOID arg)
{
    HWND dlg = (HWND)arg;
    log_buf *b = (log_buf *)calloc(1, sizeof(*b));
    if (b) log_begin(b);
    cfg_test();
    log_end();
    PostMessageW(dlg, WM_TEST_DONE, 0, (LPARAM)b);    /* the dialog frees it */
    return 0;
}

/* Opens the bank's folder in Explorer with the bank selected, or just the
 * folder if the file is gone. */
static void open_bank_folder(HWND dlg)
{
    wchar_t path[CFG_PATH_MAX], dir[CFG_PATH_MAX], *slash;
    PIDLIST_ABSOLUTE pidl = NULL;
    DWORD attr;
    GetDlgItemTextW(dlg, IDC_BANK, path, CFG_PATH_MAX);
    wcscpy(dir, path);
    slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES &&
        SUCCEEDED(SHParseDisplayName(path, NULL, &pidl, 0, NULL))) {
        HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
        CoTaskMemFree(pidl);
        if (SUCCEEDED(hr)) return;
    }
    attr = GetFileAttributesW(dir);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        ShellExecuteW(dlg, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    {
        wchar_t msg[CFG_PATH_MAX + 64];
        swprintf(msg, CFG_PATH_MAX + 64, L"The folder does not exist:\n%ls", dir);
        MessageBoxW(dlg, msg, APP_TITLE, MB_OK | MB_ICONWARNING);
    }
}

/* Puts a small shell icon on a button: beside its text, or alone (BS_ICON). */
static int button_icon(HWND btn, SHSTOCKICONID id)
{
    SHSTOCKICONINFO sii;
    memset(&sii, 0, sizeof(sii));
    sii.cbSize = sizeof(sii);
    if (FAILED(SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_SMALLICON, &sii))) return 0;
    SendMessageW(btn, BM_SETIMAGE, IMAGE_ICON, (LPARAM)sii.hIcon);    /* kept for the dialog's lifetime */
    return 1;
}

/* The folder button: a small folder icon, with a tooltip saying what it does.
 * Browse gets a magnifying glass beside its text. */
static void setup_folder_button(HWND dlg)
{
    HWND btn = GetDlgItem(dlg, IDC_OPEN_FOLDER);
    HWND tip;
    TOOLINFOW ti;
    if (!button_icon(btn, SIID_FOLDEROPEN)) SetWindowTextW(btn, L"...");
    button_icon(GetDlgItem(dlg, IDC_BROWSE), SIID_FIND);
    tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                          CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, dlg, NULL, NULL, NULL);
    if (!tip) return;
    memset(&ti, 0, sizeof(ti));
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = dlg;
    ti.uId = (UINT_PTR)btn;
    ti.lpszText = L"Open Sound Bank Folder";
    SendMessageW(tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

static void shield(HWND dlg, int id)
{
    if (!is_elevated()) SendDlgItemMessageW(dlg, id, BCM_SETSHIELD, 0, TRUE);
}

/* The program icon in the title bar and taskbar, in the sizes Windows uses. */
static void set_window_icon(HWND dlg)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    HANDLE icon_lg = LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    HANDLE icon_sm = LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                              GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (icon_lg) SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)icon_lg);
    if (icon_sm) SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)icon_sm);
}

static void about(HWND dlg)
{
    MSGBOXPARAMSW mb;
    memset(&mb, 0, sizeof(mb));
    mb.cbSize = sizeof(mb);
    mb.hwndOwner = dlg;
    mb.hInstance = GetModuleHandleW(NULL);
    mb.lpszText = BANNER;
    mb.lpszCaption = L"About";
    mb.dwStyle = MB_OK | MB_USERICON;
    mb.lpszIcon = MAKEINTRESOURCEW(IDI_APP);
    MessageBoxIndirectW(&mb);
}

static INT_PTR CALLBACK dlg_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    static const wchar_t *levels[4] = { L"Off", L"1", L"2", L"3" };
    int i;
    switch (msg) {
    case WM_INITDIALOG:
        for (i = 0; i < 4; i++) {
            SendDlgItemMessageW(dlg, IDC_REVERB, CB_ADDSTRING, 0, (LPARAM)levels[i]);
            SendDlgItemMessageW(dlg, IDC_CHORUS, CB_ADDSTRING, 0, (LPARAM)levels[i]);
        }
        SendDlgItemMessageW(dlg, IDC_LATENCY_SPIN, UDM_SETRANGE32, 20, 500);
        {
            UDACCEL acc[2] = { { 0, 5 }, { 1, 20 } };
            SendDlgItemMessageW(dlg, IDC_LATENCY_SPIN, UDM_SETACCEL, 2, (LPARAM)acc);
        }
        set_window_icon(dlg);
        setup_folder_button(dlg);
        shield(dlg, IDC_COPY);
        shield(dlg, IDC_INSTALL);
        shield(dlg, IDC_UNINSTALL);
        refresh(dlg);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_REVERB:
        case IDC_CHORUS:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                LRESULT v = SendDlgItemMessageW(dlg, LOWORD(wp), CB_GETCURSEL, 0, 0);
                if (v >= 0) save_dword(dlg, LOWORD(wp) == IDC_REVERB ? L"Reverb" : L"Chorus", (DWORD)v);
            }
            return TRUE;
        case IDC_LATENCY:
            if (HIWORD(wp) == EN_KILLFOCUS) save_latency(dlg);
            return TRUE;
        case IDOK:    /* Enter: take the typed latency */
            save_latency(dlg);
            return TRUE;
        case IDC_BROWSE: {
            wchar_t path[MAX_PATH];
            log_buf b;
            if (!pick_bank(dlg, path, L"Choose a Wavetable Bank")) return TRUE;
            log_begin(&b);
            cfg_set_bank(path, 0);
            log_end();
            log_show(dlg, &b, 0);
            refresh(dlg);
            return TRUE;
        }
        case IDC_COPY: {
            wchar_t path[MAX_PATH];
            if (!pick_bank(dlg, path, L"Choose a Bank to Copy for All Users")) return TRUE;
            if (run_admin(dlg, L"copy", path) == 0) {
                /* If the elevated copy ran as another account, this user's own
                 * setting is still there; remove it here too. */
                log_buf b;
                log_begin(&b);
                cfg_clear_user_bank();
                log_end();
            }
            refresh(dlg);
            return TRUE;
        }
        case IDC_CLEAR: {
            log_buf b;
            log_begin(&b);
            cfg_clear_user_bank();
            log_end();
            log_show(dlg, &b, 0);
            refresh(dlg);
            return TRUE;
        }
        case IDC_INSTALL:
            run_admin(dlg, L"install", NULL);
            refresh(dlg);
            return TRUE;
        case IDC_UNINSTALL:
            if (MessageBoxW(dlg,
                    L"Uninstall the ECW MIDI driver?\n\n"
                    L"This also deletes the banks copied for all users and the driver's settings "
                    L"(bank, reverb, chorus and latency).",
                    APP_TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                run_admin(dlg, L"uninstall", NULL);
                refresh(dlg);
            }
            return TRUE;
        case IDC_TEST: {
            HANDLE t;
            EnableWindow(GetDlgItem(dlg, IDC_TEST), FALSE);
            t = CreateThread(NULL, 0, test_thread, dlg, 0, NULL);
            if (t) CloseHandle(t);
            else EnableWindow(GetDlgItem(dlg, IDC_TEST), TRUE);
            return TRUE;
        }
        case IDC_OPEN_FOLDER:
            open_bank_folder(dlg);
            return TRUE;
        case IDC_RESET: {
            cfg_settings s;
            wchar_t ask[CFG_PATH_MAX + 256], bank[CFG_PATH_MAX];
            cfg_read(&s);
            if (s.all_bank[0]) cfg_expand(s.all_bank, bank, CFG_PATH_MAX);
            else cfg_expand(CFG_DEFAULT_BANK, bank, CFG_PATH_MAX);
            swprintf(ask, CFG_PATH_MAX + 256,
                     L"Reset your settings to the defaults?\n\n"
                     L"Bank: %ls%ls\nReverb: off\nChorus: off\nLatency: 80 ms",
                     bank, s.all_bank[0] ? L" (set for all users, which stays as it is)" : L"");
            if (MessageBoxW(dlg, ask, APP_TITLE, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                log_buf b;
                log_begin(&b);
                cfg_reset_user();
                log_end();
                log_show(dlg, &b, 0);
                refresh(dlg);
            }
            return TRUE;
        }
        case IDC_ABOUT:
            about(dlg);
            return TRUE;
        case IDCANCEL:
            save_latency(dlg);
            EndDialog(dlg, 0);
            return TRUE;
        }
        break;

    case WM_NOTIFY: {
        const NMHDR *n = (const NMHDR *)lp;
        if (n->idFrom == IDC_LATENCY_SPIN && n->code == UDN_DELTAPOS) {
            /* The buddy shows the new value only after this; save it then. */
            PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_LATENCY, EN_KILLFOCUS), 0);
        }
        break;
    }

    case WM_TEST_DONE: {
        log_buf *b = (log_buf *)lp;
        if (b) { log_show(dlg, b, 0); free(b); }
        EnableWindow(GetDlgItem(dlg, IDC_TEST), TRUE);
        return TRUE;
    }

    case WM_ACTIVATE:
        /* Settings may have been changed elsewhere (ecwmidicfg, another user). */
        if (LOWORD(wp) != WA_INACTIVE && IsWindowEnabled(dlg) && GetFocus() != GetDlgItem(dlg, IDC_LATENCY)) refresh(dlg);
        break;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    INITCOMMONCONTROLSEX icc;
    int argc = 0, r;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    (void)prev; (void)cmd; (void)show;

    cfg_set_log(gui_log);
    if (argv && argc >= 2 && !_wcsicmp(argv[1], L"/elevated")) {
        r = elevated_main(argc, argv);
        LocalFree(argv);
        return r;
    }
    if (argv && argc >= 2) {    /* /? or anything else: say what this is */
        MessageBoxW(NULL, L"ecwmidicfg-gui - Configure the ECW MIDI Driver\nVersion " TEXT(ECW_TOOLS_VERSION) L"\n"
                          TEXT(ECW_TOOLS_COPYRIGHT) L"\n\nRun it without arguments to open the settings. "
                          L"For scripts, use ecwmidicfg.exe.", L"ecwmidicfg-gui", MB_OK | MB_ICONINFORMATION);
        r = argc == 2 && !wcscmp(argv[1], L"/?") ? 0 : 2;
        LocalFree(argv);
        return r;
    }
    if (argv) LocalFree(argv);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);    /* for the shell (opening the bank's folder) */

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);
    DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_MAIN), NULL, dlg_proc, 0);
    return 0;
}
