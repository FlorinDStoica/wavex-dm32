// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_views.h"
#include "call_view.h"
#include "channel_views.h"
#include "digital_views.h"
#include "message_views.h"
#include "morse.h"
#include "number_entry.h"
#include "radio_views.h"
#include "sstv_view.h"
#include "support_tools.h"
#include "aprs_app.h"
#include "clock.h"
#include "diagnostics.h"
#include "fm.h"
#include "games.h"
#include "monitors.h"
#include "navigation.h"
#include "receiver_tools.h"
#include "ssdv_app.h"
#include "sweep_tools.h"
#include "weather_view.h"
#include "ism433_view.h"
#include "sonde_view.h"

static void fm_draw(void) { fm_draw_part(1); }
static void radio_check_draw(void) { radiochk_draw(1); }
static void dmr_check_draw(void) { dmrchk_draw(1); }
static void p25_monitor_draw(void) { p25_draw(1); }
static void signals_full_draw(void) { signals_draw(1); }

static void graph_draw_full(void) { graph_draw(1); }
static void tone_draw_full(void) { tone_draw(1); }
static void morse_draw_full(void) { morse_draw(1); }
static void smeter_draw_full(void) { smeter_draw(1); }
static void waypt_draw_full(void) { waypt_draw(1); }
static void dtmf_draw_full(void) { dtmf_draw(1); }
static void wiresx_draw_full(void) { wiresx_draw(1); }
static void inbox_draw_full(void) { inbox_draw(1); }
static void net_draw_full(void) { net_draw(1); }
static void scan_draw_full(void) { scan_draw_part(1); }
static void text_draw_full(void) { text_draw(1); }

typedef struct {
	void (*draw)(void);
	void (*key)(int);
} ui_app_view_t;

static const ui_app_view_t views[A_NONE] = {
	[A_TOOLS] = { tools_draw, tools_key },
	[A_RSSI] = { graph_draw_full, graph_key },
	[A_TONE] = { tone_draw_full, tone_key },
	[A_MORSE] = { morse_draw_full, morse_key },
	[A_REF] = { ref_draw, ref_key },
	[A_CB] = { cb_draw, cb_key },
	[A_CLONE] = { clone_draw, clone_key },
	[A_SMETER] = { smeter_draw_full, smeter_key },
	[A_WAYPT] = { waypt_draw_full, waypt_key },
	[A_DTMF] = { dtmf_draw_full, dtmf_key },
	[A_WIRESX] = { wiresx_draw_full, wiresx_key },
	[A_GW] = { gw_open, gw_key },
	[A_MSGS] = { msgs_draw, msgs_key },
	[A_INBOX] = { inbox_draw_full, inbox_key },
	[A_CHATS] = { chats_draw, chats_key },
	[A_DV] = { dvapps_draw, dvapps_key },
	[A_IMAGES] = { images_draw, images_key },
	[A_NET] = { net_draw_full, net_key },
	[A_LIGHT] = { light_draw, 0 },
	[A_KEYTEST] = { keytest_draw, 0 },
	[A_CHANNELS] = { channels_draw, channels_key },
	[A_ZONES] = { zones_draw, zones_key },
	[A_SCAN] = { scan_draw_full, scan_key },
	[A_TEXT] = { text_draw_full, text_key },
	[A_CALL] = { call_open, 0 },
	[A_DUAL] = { dual_draw, dual_key },
	[A_REPEAT] = { repeaters_draw, repeaters_key },
	[A_RECENT] = { recent_draw, recent_key },
	[A_PAGER] = { pager_draw, pager_key },
	[A_SSTV] = { sstv_draw, 0 },
	[A_CONTACTS] = { contacts_draw, contacts_key },
	[A_CHEDIT] = { ched_draw, 0 },
	[A_FIND] = { find_draw, find_key },
	[A_TRACKAPP] = { trackapp_draw, trackapp_key },
	[A_NUMENT] = { nument_draw, 0 },
	[A_APRS] = { aprs_draw, aprs_key },
	[A_CLOCK] = { clock_draw, clock_key },
	[A_DMRCHK] = { dmr_check_draw, dmrchk_key },
	[A_FCOUNT] = { fcount_draw, fcount_key },
	[A_FM] = { fm_draw, fm_key },
	[A_GAME] = { games_draw, games_key },
	[A_GPS] = { gps_draw, gps_key },
	[A_HUNT] = { hunt_draw, hunt_key },
	[A_P25] = { p25_monitor_draw, p25_key },
	[A_RADIOCHK] = { radio_check_draw, radiochk_key },
	[A_SCOPE] = { scope_app_draw, scope_app_key },
	[A_SIGNALS] = { signals_full_draw, signals_key },
	[A_SSDV] = { ssdv_open, ssdv_key },
	[A_WEATHER] = { weather_draw, weather_key },
	[A_WXALERT] = { weather_alert_draw, 0 },
	[A_SONDE] = { sonde_ui_draw_full, sonde_ui_key },
	[A_ISM433] = { ism_ui_draw_full, ism_ui_key },
};

void ui_app_draw(ui_app_t app, ui_list_t *list)
{
	if (app == A_SAT) { sats_draw(list); return; }
	if (app == A_VOR) { vor_draw(list); return; }
	if ((unsigned)app >= A_NONE || !views[app].draw) return;
	views[app].draw();
}

void ui_app_key(ui_app_t app, ui_list_t *list, int key)
{
	if (app == A_SAT) { sats_key(list, key); return; }
	if (app == A_VOR) { vor_key(list, key); return; }
	if ((unsigned)app >= A_NONE || !views[app].key) return;
	views[app].key(key);
}
