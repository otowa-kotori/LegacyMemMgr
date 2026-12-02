#pragma once

#define IDI_APPICON                     100
#define IDR_MAINMENU                    101
#define IDR_MAINACCEL                   102

// Menu: File
#define IDM_FILE_RUNAS_ADMIN            1001
#define IDM_FILE_EXIT                   1003

// Menu: Options
#define IDM_OPT_ALWAYS_ON_TOP           1101
#define IDM_OPT_CLOSE_TO_TRAY           1103

// Menu: View
#define IDM_VIEW_REFRESH                1201
#define IDM_SPEED_HIGH                  1202
#define IDM_SPEED_NORMAL                1203
#define IDM_SPEED_LOW                   1204
#define IDM_SPEED_PAUSED                1205

// Accelerators
#define ID_ACCEL_KILL                   1301
#define ID_ACCEL_KILL_TREE              1302
#define ID_ACCEL_TRIM_ALL               1303

// Context Menu: Process List
#define IDM_CTX_KILL                    1401
#define IDM_CTX_KILL_TREE               1402
#define IDM_CTX_TRIM_PROC               1403
#define IDM_CTX_OPEN_DIR                1404

// Context Menu: System Tray
#define IDM_TRAY_RESTORE                1501
#define IDM_TRAY_TRIM_ALL               1502
#define IDM_TRAY_RUNAS_ADMIN            1503
#define IDM_TRAY_EXIT                   1504

// Main Window Child Controls
#define IDC_MAIN_TAB                    2001
#define IDC_MAIN_STATUS                 2002

// Tab Page 1: Processes
#define IDC_PROC_FILTER_EDIT            2101
#define IDC_PROC_FILTER_CLEAR           2102
#define IDC_PROC_BTN_KILL               2103
#define IDC_PROC_BTN_KILL_TREE          2104
#define IDC_PROC_BTN_TRIM_ALL           2105
#define IDC_PROC_LISTVIEW               2106

// Tab Page 2: Performance & Alerts
#define IDC_PERF_GRAPH_CANVAS           2201
#define IDC_PERF_STATS_PANEL            2202
#define IDC_CFG_CHK_BANNER              2210
#define IDC_CFG_CHK_SOUND               2211
#define IDC_CFG_CHK_AUTOTRIM            2212
#define IDC_CFG_EDT_PHYS_PCT            2213
#define IDC_CFG_EDT_COMMIT_PCT          2214
#define IDC_CFG_EDT_COOLDOWN            2215
#define IDC_CFG_BTN_SAVE                2216
#define IDC_CFG_BTN_TEST_ALERT          2217
#define IDC_CFG_BTN_TRIM_NOW            2218

// Alert Banner Child Controls
#define IDC_BANNER_KILL_TREE            2301
#define IDC_BANNER_TRIM_MEM             2302
#define IDC_BANNER_OPEN_MAIN            2303
#define IDC_BANNER_MUTE_2MIN            2304

// Timers & Custom Messages
#define IDT_SAMPLE_TIMER                3001
#define IDT_TRAY_FLASH_TIMER            3002
#define WM_APP_TRAYICON                 (WM_APP + 1)
#define WM_APP_BANNER_ACTION            (WM_APP + 2)

// Global Hotkey IDs
#define IDHK_EMERGENCY_PRIMARY          4001
#define IDHK_EMERGENCY_FALLBACK         4002
