/*
 * cfgcore - installs, removes and configures the ecwmidi MIDI driver. Shared by
 * ecwmidicfg (command line) and ecwmidicfg-gui (dialog).
 *
 * Settings are in Software\Xlfdll\ECWMidi: per user under
 * HKEY_CURRENT_USER, and for all users under HKEY_LOCAL_MACHINE (the bank
 * chosen with a copy). The driver uses a user's own value when there is one,
 * and applies changes while it plays.
 */
#ifndef ECW_CFGCORE_H
#define ECW_CFGCORE_H

#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define CFG_SETTINGS     L"Software\\Xlfdll\\ECWMidi"
#define CFG_BANKS_DIR    L"Xlfdll\\ECWToolkit\\Banks"      /* under %ProgramData% */
#define CFG_DEFAULT_BANK L"%SystemRoot%\\System32\\drivers\\EAPCI2M.ECW"
#define CFG_DEVICE_NAME  L"ECW Synth (AudioPCI)"
#define CFG_PATH_MAX     (MAX_PATH * 2)

/* Where messages go: error is 1 for failures, 0 for progress. The default sink
 * prints to stdout and stderr. */
typedef void (*cfg_log_fn)(int error, const wchar_t *text);
void cfg_set_log(cfg_log_fn fn);
void cfg_log(int error, const wchar_t *fmt, ...);
void cfg_error(const wchar_t *what, DWORD code);    /* "what: <system message>" */

typedef struct {
    wchar_t user_bank[CFG_PATH_MAX];    /* this user's Bank, or "" */
    wchar_t all_bank[CFG_PATH_MAX];     /* all users' Bank, or "" */
    DWORD   reverb, chorus, latency;    /* this user's, or all users', or the defaults */
} cfg_settings;

typedef struct {
    int     targets;                    /* 1 on 32-bit Windows, 2 on 64-bit */
    int     wow[2];                     /* 1: the 32-bit programs' entry */
    wchar_t slot[2][16];                /* Drivers32 name (midi3), or "" if not registered */
} cfg_status;

typedef struct {
    DWORD   file_size;
    int     v3;                         /* layout: 1 = v3 (aligned), 0 = v2 */
    unsigned instruments, samples, patch_maps, drum_maps;
    char    name[81];                   /* waveset name from the header */
} cfg_bank_info;

void cfg_read(cfg_settings *s);
void cfg_driver_status(cfg_status *st);

/* All return 0 on success. */
int cfg_check_bank(const wchar_t *path, cfg_bank_info *info);   /* info may be NULL */
int cfg_set_bank(const wchar_t *path, int all_users);           /* all_users: copy it (administrator) */
int cfg_clear_user_bank(void);                                  /* back to all users' bank or the default */
int cfg_set_dword(const wchar_t *name, DWORD v);                /* Reverb, Chorus, Latency */
int cfg_reset_user(void);                                       /* removes this user's settings */
int cfg_install(void);                                          /* administrator */
int cfg_uninstall(void);                                        /* administrator */
int cfg_test(void);                                             /* plays a scale through the driver */

/* Expands environment strings such as %SystemRoot% (for showing the default). */
void cfg_expand(const wchar_t *in, wchar_t *out, DWORD cch);

#endif
