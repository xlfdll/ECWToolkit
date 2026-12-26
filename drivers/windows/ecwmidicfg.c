/*
 * ecwmidicfg - installs, removes and configures the ecwmidi MIDI driver.
 *
 *   ecwmidicfg install      copy the driver into Windows and register it (administrator)
 *   ecwmidicfg uninstall    unregister and delete it, with the copied banks and settings (administrator)
 *   ecwmidicfg show         show the settings and where the driver is registered
 *   ecwmidicfg bank PATH    choose your .ECW bank (checked before it is saved)
 *   ecwmidicfg bank /copy PATH
 *                           copy the bank to %ProgramData%\Xlfdll\ECWToolkit\Banks
 *                           and make it the bank for all users (administrator)
 *   ecwmidicfg reverb 0-3   synth reverb
 *   ecwmidicfg chorus 0-3   synth chorus
 *   ecwmidicfg latency MS   output buffering, 20-500 ms
 *   ecwmidicfg reset        remove your settings (bank, reverb, chorus, latency)
 *   ecwmidicfg test         play a short scale through the installed driver
 *
 * The work is done in cfgcore.c, shared with ecwmidicfg-gui.
 */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "cfgcore.h"
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "version.h"

static void cli_log(int error, const wchar_t *text)
{
    if (error) fwprintf(stderr, L"ecwmidicfg: %ls\n", text);
    else wprintf(L"%ls\n", text);
}

static int show(void)
{
    cfg_settings s;
    cfg_status st;
    wchar_t def[CFG_PATH_MAX];
    int i;

    cfg_read(&s);
    cfg_driver_status(&st);
    if (s.user_bank[0]) wprintf(L"Bank     %ls (your setting)\n", s.user_bank);
    else if (s.all_bank[0]) wprintf(L"Bank     %ls (all users)\n", s.all_bank);
    else { cfg_expand(CFG_DEFAULT_BANK, def, CFG_PATH_MAX); wprintf(L"Bank     %ls (default)\n", def); }
    if (s.user_bank[0] && s.all_bank[0]) wprintf(L"         all users: %ls (overridden by yours)\n", s.all_bank);
    wprintf(L"Reverb   %lu\nChorus   %lu\nLatency  %lu ms\n", s.reverb, s.chorus, s.latency);
    for (i = 0; i < st.targets; i++) {
        const wchar_t *who = st.wow[i] ? L"32-bit" : L"native";
        if (st.slot[i][0]) wprintf(L"Driver   registered as %ls (%ls programs)\n", st.slot[i], who);
        else wprintf(L"Driver   not registered for %ls programs\n", who);
    }
    return 0;
}

static void usage(void)
{
    wprintf(L"ecwmidicfg - Install and Configure the ECW MIDI Driver\nVersion " TEXT(ECW_TOOLS_VERSION) L"\n" TEXT(ECW_TOOLS_COPYRIGHT) L"\n\n"
            L"  ecwmidicfg install      copy the driver into Windows and register it (administrator)\n"
            L"  ecwmidicfg uninstall    unregister and delete it, with the copied banks and settings\n"
            L"                          (administrator)\n"
            L"  ecwmidicfg show         show the settings and the registration\n"
            L"  ecwmidicfg bank PATH    choose your .ECW bank (used where it is)\n"
            L"  ecwmidicfg bank /copy PATH\n"
            L"                          copy the bank into %%ProgramData%%\\" CFG_BANKS_DIR L"\n"
            L"                          and use it for all users (administrator)\n"
            L"  ecwmidicfg reverb 0-3   synth reverb (0 = off)\n"
            L"  ecwmidicfg chorus 0-3   synth chorus (0 = off)\n"
            L"  ecwmidicfg latency MS   output buffering, 20-500 ms\n"
            L"  ecwmidicfg reset        remove your settings: bank, reverb, chorus, latency\n"
            L"                          (the bank set for all users stays)\n"
            L"  ecwmidicfg test         play a short scale through the driver\n\n"
            L"Changes apply to music that is already playing.\n");
}

int wmain(int argc, wchar_t **argv)
{
    setlocale(LC_ALL, "");    /* print system messages and paths in the console's language */
    cfg_set_log(cli_log);
    if (argc == 2 && !wcscmp(argv[1], L"install")) return cfg_install();
    if (argc == 2 && !wcscmp(argv[1], L"uninstall")) return cfg_uninstall();
    if (argc == 2 && !wcscmp(argv[1], L"show")) return show();
    if (argc == 2 && !wcscmp(argv[1], L"test")) return cfg_test();
    if (argc == 2 && !wcscmp(argv[1], L"reset")) return cfg_reset_user();
    if (argc == 3 && !wcscmp(argv[1], L"bank")) return cfg_set_bank(argv[2], 0);
    if (argc == 4 && !wcscmp(argv[1], L"bank") && (!_wcsicmp(argv[2], L"/copy") || !wcscmp(argv[2], L"--copy")))
        return cfg_set_bank(argv[3], 1);
    if (argc == 3 && (!wcscmp(argv[1], L"reverb") || !wcscmp(argv[1], L"chorus") || !wcscmp(argv[1], L"latency"))) {
        wchar_t *end;
        unsigned long v = wcstoul(argv[2], &end, 10);
        int lat = !wcscmp(argv[1], L"latency");
        if (*end || end == argv[2] || (lat ? (v < 20 || v > 500) : v > 3)) {
            fwprintf(stderr, L"ecwmidicfg: bad value %ls\n", argv[2]);
            return 2;
        }
        return cfg_set_dword(!wcscmp(argv[1], L"reverb") ? L"Reverb" : lat ? L"Latency" : L"Chorus", (DWORD)v);
    }
    usage();
    return argc == 1 ? 0 : 2;
}
