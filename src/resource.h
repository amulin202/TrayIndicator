#pragma once

// Dialog resources
#define IDD_GENERAL_PAGE    101
#define IDD_OVERLAY_MAIN    102
#define IDD_ABOUT           103
#define IDD_SETTINGS        104
#define IDD_BATTERY_PANEL   105

// Tray / settings commands
#define IDM_OPTION          0x8001
#define IDM_EXIT            0x8003
#define IDM_ABOUT           0x8007
#define IDM_LANG_ZH         0x8010
#define IDM_LANG_EN         0x8011
#define IDM_BATTERY_NONE    0x8020
#define IDM_BATTERY_REFRESH 0x8021
#define IDM_BATTERY_ALERTS  0x8022
#define IDM_BATTERY_PANEL   0x8023
#define IDM_BATTERY_PAUSE   0x8024
#define IDM_BATTERY_AUTO    0x8025
#define IDM_TOGGLE_BLOCK    0x8030
#define IDM_BOSS_TOGGLE     0x8031
#define IDM_RESTORE_WINDOWS 0x8032
#define IDM_BATTERY_FIRST   0x9000
#define IDM_BATTERY_LAST    0x9fff

// General page controls (IDD_GENERAL_PAGE)
#define IDC_LOC_LT          1003
#define IDC_LOC_RB          1011
#define IDC_CTRL_TIPS       1020
#define IDC_CUSTOM_SKIN     1021
#define IDC_SOUND_TIPS      1022
#define IDC_AUTO_START      1023
#define IDC_SCREEN_TIPS     1024
#define IDC_ICON_STYLE      1025
#define IDC_VOLUME_WHEEL    1026
#define IDC_SCROLL_MUTE     1032
#define IDC_CTRL_LEFT       1033
#define IDC_STARTUP_NUM     1034
#define IDC_SOUND_VOL_LBL   1036
#define IDC_SOUND_VOL       1037
#define IDC_SOUND_ALL_LOCKS 1038

// Settings container controls (IDD_SETTINGS)
#define IDC_SETTINGS_TABS   1090

// OSD tab controls
#define IDC_OSD_MODE        1101
#define IDC_OSD_LAYOUT      1102
#define IDC_OSD_MONITOR     1103
#define IDC_OSD_SCALE       1104
#define IDC_OSD_OPACITY     1105
#define IDC_OSD_DURATION    1106
#define IDC_OSD_THEME       1107
#define IDC_OSD_KEY_CAPS    1110
#define IDC_OSD_PIN_CAPS    1113
#define IDC_OSD_DRAGGABLE   1116
#define IDC_OSD_RESET_POS   1117
#define IDC_OSD_PREVIEW     1118
#define IDC_MUTE_OVERLAY    1119

// Tray tab controls
#define IDC_INDEP_TRAY      1120
#define IDC_TRAY_KEY_CAPS   1121
#define IDC_POLL_SECONDS    1125
#define IDC_HOTKEY_ENABLE   1126
#define IDC_HOTKEY_EDIT     1127
#define IDC_HOTKEY_WIN      1128
#define IDC_ACTIVE_COLOR_LBL 1129
#define IDC_ACTIVE_COLOR    1140
#define IDC_WIN11_PROMOTE   1141
#define IDC_HIDE_DEF_TRAY   1169
#define IDC_IME_MODE_LBL    1170
#define IDC_IME_MODE_NONE   1171
#define IDC_IME_MODE_COVER  1172
#define IDC_IME_MODE_TRISTATE 1173
#define IDC_IME_MODE_NOTE   1174

// Battery tab controls
#define IDC_BATT_LOW_THRESH 1130
#define IDC_BATT_INTERVAL   1131
#define IDC_BATT_ALERTS     1132
#define IDC_CONN_ALERTS     1133
#define IDC_BATT_HISTORY    1134
#define IDC_BATT_SYSTEM     1142
#define IDC_BATT_STYLE_LBL  1143
#define IDC_BATT_STYLE      1144
#define IDC_BATT_AUTO_LOW   1145
#define IDC_BATT_FULL_ALERT 1146
#define IDC_QUIET_HOURS     1147
#define IDC_QUIET_START     1148
#define IDC_QUIET_END       1149

// Device panel controls (IDD_BATTERY_PANEL)
#define IDC_PANEL_LIST      1200
#define IDC_PANEL_STATUS    1201
#define IDC_PANEL_REFRESH   1202
#define IDC_PANEL_PAUSE     1203
#define IDC_PANEL_TOGGLE    1205
#define IDC_PANEL_COPY_DIAG 1206
#define IDC_PANEL_EXPORT    1207

// Keys tab controls
#define IDC_DISABLE_KEYS    1300
#define IDC_KEYS_LIST       1301
#define IDC_CAPTURE_KEY     1302
#define IDC_BLOCK_FN        1303
#define IDC_KEYS_NOTE       1311
#define IDC_CAPTURE_STATUS  1312
#define IDC_FN_HINT         1314

// Boss key tab controls
#define IDC_BOSS_ENABLE     1320
#define IDC_BOSS_HOTKEY     1321
#define IDC_BOSS_WIN        1322
#define IDC_BOSS_FOREGROUND 1323
#define IDC_BOSS_APPS       1324
#define IDC_BOSS_TITLES     1325
#define IDC_BOSS_REFRESH    1326
#define IDC_BOSS_MUTE       1327
#define IDC_BOSS_PAUSE      1328

// Licenses RCDATA
#define IDR_LICENSE_KEYSENTRY       4000
#define IDR_LICENSE_CAPLOCK         4001
#define IDR_LICENSE_JXT             4002
#define IDR_LICENSE_BATTERY_IND     4003
#define IDR_LICENSE_WIN_BATTERY     4004
