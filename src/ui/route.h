// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <stdint.h>

typedef enum { S_HOME, S_APPS, S_SETTINGS, S_ABOUT, S_APP, S_PIN, S_PC } ui_screen_t;	// S_PC (1.3.1): the PC at work over the cable
typedef enum { A_P25, A_SCOPE, A_SCAN, A_CONTACTS, A_ZONES, A_CHANNELS, A_RECENT, A_APRS, A_SAT, A_WEATHER, A_REPEAT,
       A_FM, A_PAGER, A_DUAL, A_CLOCK, A_TOOLS, A_TEXT, A_GPS, A_KEYTEST, A_RADIOCHK, A_SIGNALS, A_HUNT, A_GAME, A_RSSI, A_TONE, A_MORSE, A_CALL, A_REF, A_LIGHT, A_CB, A_CLONE, A_SMETER, A_WAYPT, A_DTMF, A_WIRESX, A_NET,
       A_CHEDIT, A_FIND, A_VOR, A_FCOUNT, A_TRACKAPP, A_WXALERT, A_NUMENT, A_SSTV, A_DMRCHK, A_GW, A_SSDV, A_MSGS, A_INBOX, A_DV, A_CHATS, A_IMAGES, A_SONDE, A_ISM433, A_NONE } ui_app_t;	// A_GW: Reflectors (gw.inc, EA7JRS); A_SSDV: SSDV images (ssdv.inc, EA7JRS)

void open_app(ui_app_t app);
void ui_switch_app_view(ui_app_t app);
void ui_enter_app_view(ui_app_t app);
void ui_leave_app(void);
void ui_open_home(void);
void ui_open_apps(void);
void ui_open_settings(void);
void ui_open_settings_root(void);
void ui_open_about(void);
ui_screen_t ui_screen_current(void);
int ui_is_app(ui_app_t app);
void ui_home_update_name(void);
void ui_mark_emergency_heard(void);
void ui_mark_aprs_unread(void);
void ui_request_channel_tg(uint32_t first_digit);
