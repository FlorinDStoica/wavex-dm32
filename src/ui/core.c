// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32 screens. Coordinates are inside the visible area (220 x 310): the case's bezel hides the panel's edges.
// The APRS app (aprs_ui.inc): Copyright (C) 2026 Manuel - EA7JRS
#include "mini.h"
#include "ui.h"
#include "weather_view.h"
#include "ism433_view.h"
#include "sonde_view.h"
#include "app_views.h"
#include "aprs_app.h"
#include "monitors.h"
#include "chrome.h"
#include "channel_views.h"
#include "call_view.h"
#include "digital_views.h"
#include "message_views.h"
#include "sstv_view.h"
#include "morse.h"
#include "clock.h"
#include "draw.h"
#include "diagnostics.h"
#include "fm.h"
#include "ssdv_app.h"
#include "sweep_tools.h"
#include "support_tools.h"
#include "name_entry.h"
#include "number_entry.h"
#include "format.h"
#include "list.h"
#include "navigation.h"
#include "route.h"
#include "pc_progress.h"
#include "pin.h"
#include "preferences.h"
#include "receiver_tools.h"
#include "radio_views.h"
#include "settings_view.h"
#include "overlay.h"
#include "launcher.h"
#include "tick.h"
#include "games.h"
#include "home.h"
#include "track.h"
#include "fmpre.h"
#include "chans.h"
#include "chmode.h"		// 1.7: each mode's channel settings (Quick settings: chm_has_tg)
#include "gfx.h"
#include "gps.h"
#include "geo.h"
#include "tonefind.h"
#include "same.h"
#include "region.h"
#include "bandplan.h"
#include "fmath.h"
#include "fonts.h"
#include "icons.h"
#include "radio.h"
#include "boot.h"
#include "rf.h"
#include "rds.h"
#include "flash.h"
#include "settings.h"
#include "p25.h"
#include "board.h"
#include "p25tx.h"
#include "nxdn.h"
#include "ysf.h"
#include "analog.h"
#include "wxtext.h"
#include "c7000.h"
#include "voice.h"
#include "phy.h"		// (1.7 test2: Radio check shows the last digital transmission's modulator underruns)
#include "inbox.h"
#include "aprs.h"
#include "pocsag.h"
#include "sstv.h"
#include "sstvtx.h"
#include "flex.h"
#include "sats.h"
#include "codec.h"
#include "dmr.h"
#include "iddb.h"
#include "waypts.h"
#include "contacts.h"
#include "gps.h"
#include "fsk4.h"
#include "crypt.h"
#include "port.h"
#include "net.h"
#include "hotspot.h"
#include "t3.h"
#include "m17.h"
#include "dpmr.h"
#include "chmode.h"		// 1.7: dPMR's IDs as a dPMR radio shows them
#include "dstar.h"
#include "cal.h"

#include "version.h"
radio_view_t rv;
static ui_list_t active_list = { .hint_y = -1 };
ui_list_t *ui_screen_list(void) { return &active_list; }

static ui_screen_t screen;
static ui_app_t app_id = A_NONE;
static uint32_t idle_key_ms;
static ui_home_entry_t home_entry;
static ui_toast_t active_toast;
static int theme_redraw;
static void ui_key2(int k);


static uint32_t skip_ms = 999999;	// 1.3: since * locked a channel out of the scan (* again within 3 s: for good)
static void toast(const char *s);
// What the LED's All setting shows (led.h): bit 1 an emergency (yours, one received until a key, a weather alert), bit 2
// something unread (an APRS message, a text, a page: until its app is opened)
static uint8_t led_unread, led_emerg_rx;	// led_unread: 1 APRS, 2 text, 4 page, 8 a missed private call (1.6)
int ui_led_flags(void) { return (aprs_emergency_on() || led_emerg_rx || radio_wx_alert() ? 1 : 0) | (led_unread ? 2 : 0); }	// 1.2: 0 off, 1 receive green / transmit red, 2 and a blink every 5 s while the screen is dim
static int page_wake, page_snd;
int ui_page_wake(void) { int w = page_wake; page_wake = 0; return w; }	// a page came in: main.c lights the screen

void settings_apply(int i)
{
	ui_preference_effect_t effect = ui_preferences_apply(i, 0);
	switch (effect) {
	case UI_PREF_EDIT_OFFSET: case UI_PREF_EDIT_TG: case UI_PREF_EDIT_TIMEZONE: case UI_PREF_EDIT_APRS:
		nument_request(effect);
		break;
	case UI_PREF_RETHEME: theme_redraw = 1; break;
	case UI_PREF_CREATE_PIN: pin_begin(1); screen = S_PIN; pin_draw(); break;
	case UI_PREF_APPLIED: break;
	}
}

// ---- status bar: time left; GPS, signal bars and battery right ----
static int key_lock, raw_key, lock_fired;
int ui_key_locked(void) { return key_lock; }	// (tests)	// hold Back on the home screen for 1.5 s: the keys lock (PTT still works)
static uint8_t unread_txt, missed_calls;	// 1.6: DMR texts not read, private calls not answered (bugs 41, 42)
void status_bar(void)
{
	const ui_status_bar_t bar = { &rv, key_lock, unread_txt, missed_calls, 0 };	// (1.8 test6: the zone is on the home card, PR #246)
	chrome_status_draw(&bar);
}

void toast_c(const char *s, color_t c) { toast_show(&active_toast, screen == S_HOME, s, c); }
static void toast(const char *s) { toast_c(s, C_GROUP); }
void toast_again(void) { toast_repaint(&active_toast, screen == S_HOME); }
void ui_toast(const char *s) { toast(s); }
void ui_overlay_hold(uint32_t ms) { active_toast.remaining_ms = ms; }
uint8_t ui_overlay_sequence(void) { return active_toast.sequence; }
int ui_overlay_visible(void) { return active_toast.remaining_ms != 0; }
void ui_mark_emergency_heard(void) { led_emerg_rx = 1; }
void ui_mark_aprs_unread(void) { led_unread |= 1; }
int ui_pc_active(void) { return pc_progress_active(screen); }
void ui_pc_note(const char *what, uint32_t done, uint32_t total, int fin)
{
	pc_progress_note(&screen, what, done, total, fin);
}

static void home_draw(void) { home_render(&home_entry); }
static void home_freq(void) { home_draw_frequency(&home_entry); }


// The web demo's "try this" buttons: open an app by its place in the list (dock: NAPPS + 0..3), -1 home
#if defined(WASM) || !defined(__csky__)	// (the website, and the PC simulator's tests)
void ui_notes(int *t, int *c) { *t = unread_txt; *c = missed_calls; }	// 1.6: tests: the TXT and CALL counts on the top bar
void ui_demo_setting(int i, int v)	// the website's Studio preview: a Settings row, applied as on the radio
{
	if (i < 0 || i >= NSET) return;
	ui_setting(i)->v = (uint8_t)v; settings_apply(i); theme_redraw = 0; ui_redraw();
}
#endif
void ui_demo_theme(int v) { ui_setting(SET_THEME)->v = (uint8_t)v; *slot(SET_THEME) = (uint8_t)v; settings_apply(SET_THEME); theme_redraw = 0; ui_redraw(); }	// pictures: a theme
void ui_demo_tz(int v) { ui_setting(SET_TZ)->v = (uint8_t)v; *slot(SET_TZ) = (uint8_t)v; }	// the web demo: New York time
int ui_demo_offs(void) { return ui_setting(SET_OFFS)->v; }	// tests: the Offset row (the automatic offset)
// ---- an app's page: the status bar, a title, a body ----
static uint8_t redraw_soft;		// an app drawn again over itself (its parts paint their own background): no clear first
void app_title(const char *t)
{
	if (!redraw_soft) { gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG); active_list.hint_y = -1; }
	status_bar();
	if (gfx_text_w(&f_big, t) <= SAFE_W - 8) gfx_text_c(&f_big, SAFE_W / 2, 19, t, C_TEXT, C_BG);
	else if (gfx_text_w(&f_med, t) <= SAFE_W - 8) gfx_text_c(&f_med, SAFE_W / 2, 22, t, C_TEXT, C_BG);	// 1.6: a title too wide for the big size (it was cut at both edges)
	else { char c[64]; strncpy(c, t, 60); c[60] = 0; fit_dots(&f_med, c, SAFE_W - 8); gfx_text_c(&f_med, SAFE_W / 2, 22, c, C_TEXT, C_BG); }	// 1.7: and too wide for that (a zone's 16 letters): cut with ".."
}

#include "boot.h"
static uint32_t raw_ms;
void ui_key_raw(int k)
{
	if (k != raw_key) { raw_key = k; raw_ms = 0; lock_fired = 0; }
	if (screen != S_APP || app_id != A_KEYTEST) return;
	keytest_raw(k);
}

// ---- lists: iOS grouped rows (channels, zones, weather) ----
// 1.7: a thin bar at the right of a list that has more rows than the screen shows: how long the list is and where in it
// the rows on screen are (there was nothing to say that DMR & digital has 17 rows below its first five). Each pixel
// painted once (issue #74)


static int chan_zone(void)	// a zone with channels: the radio's own, else the first that has any; -1 none
{
	if (zone_len(radio_zone())) return radio_zone();
	for (int z = 0; z < zone_count(); z++) if (zone_len(z)) return z;
	return -1;
}
static void ch_note(void)	// 1.3: "CH" and the zone: the step of the mode button's round that is the channels
{
	char t[40], *p = put_s(t, "CH  "); strncpy(p, zone_name(radio_zone()), 16); p[16] = 0;
	toast_c(t, C_TEAL);
}
static void to_channels(void)
{
	int z = chan_zone();
	ui_setting(SET_MODE)->v = 0; settings_apply(SET_MODE);	// the VFO keeps FM for next time
	if (z < 0) { toast("No channels loaded"); return; }
	if (z == radio_zone()) radio_toggle_vfo(); else radio_select(z, 0);
}
static void mode_button(void)
{
	int was = 0, entered = 0;
	if (rv.scan) radio_scan(0);
	if (!radio_is_vfo()) {				// a channel: the VFO in FM on its frequency, clean (1.3)
		entered = 1;
		was = vfo_clean();
		ui_setting(SET_MODE)->v = 0;
		radio_set_dmr(0, ui_setting(SET_CC)->v, ui_setting(SET_TS)->v + 1, TG_OF(ui_setting(SET_TG)->v));	// (on a channel: no retune)
		saved.v[SET_MODE] = 0; settings_dirty();
		radio_toggle_vfo();
	} else {
		// 1.1.3: every mode again, as in 1.1.1 (1.1.2's short cycle hid YSF, M17, D-STAR, dPMR and SSB: GitHub #12):
		// FM, AM (1.3), SSB, P25, DMR, NXDN, NXDN96, YSF, M17, D-STAR, dPMR, then back to the channels
		static const int8_t next[11] = { 10, 2, 4, 1, 6, -1, 7, 8, 5, 3, 9 };	// by Settings' Mode value
		int m = ui_setting(SET_MODE)->v;
		int nx = m >= 0 && m < 11 ? next[m] : 0;
		if (rf_is_air(rv.hz)) nx = -1;		// 1.3.1: the air band is AM only (the radio hears it as AM in any mode): back to the channels
		if (nx < 0) { to_channels(); home_draw(); if (!radio_is_vfo()) ch_note(); return; }
		ui_setting(SET_MODE)->v = (uint8_t)nx;
		settings_apply(SET_MODE);
	}
	home_draw();			// the mode pill shows the new mode: no pop-up over the card
	vfo_clean_note(was);
	// 1.3.1 (video IMG_0029): just onto the VFO from a channel: how to get back (a press here steps the mode)
	if (entered && !was && radio_is_vfo() && !ui_setting(SET_SK1L)->v)
		toast(rf_is_air(rv.hz) ? "VFO. SK1 again: the channel" : "VFO. Hold SK1: the channel");
}


// DMR privacy (crypt.h) in saved.x: [64] type, [65..66] basic key, [67] key ID, [68..99] key (the PC page), [100] encrypt TX
void ui_crypt_apply(void)
{
	crypt_set(saved.x[64], (uint16_t)(saved.x[65] << 8 | saved.x[66]), saved.x[67], &saved.x[68], saved.x[100]);
}
void ui_reapply(void) { analog_apply(); ui_crypt_apply(); }
// 1.2.1: the standard DCS code in a 23-bit word the chip read off the air (0x69 / 0x6A), which can sit at any
// rotation and either way up, as the stock firmware's code search takes it. An inverted code is also some other
// code the right way up (D023I = D047N): "own", the channel's code, is tried first so the answer is in its terms.
// Returns the code (octal digits as a number, 0 none), *inv = inverted
static int light_home;

// ---- key actions (Settings > Keys): what SK1, and SK1 / SK2 / P1 / P2 held, do ----
static void key_action(int a)
{
	switch (a) {
	case 1: fm_button(); return;
	case 2: light_home = screen == S_HOME; open_app(A_LIGHT); return;
	case 3: radio_monitor(!radio_monitoring()); toast(radio_monitoring() ? "Monitor on" : "Monitor off"); if (screen == S_HOME) home_pills(); return;
	case 4: if (screen != S_HOME) { screen = S_HOME; home_draw(); } radio_scan(!radio_scanning()); home_live(); return;
	case 5: open_app(A_CALL); return;
	case 6: open_app(A_SMETER); return;
	case 7: { int was = radio_is_vfo() ? 0 : vfo_clean(); radio_toggle_vfo(); if (screen == S_HOME) home_draw(); vfo_clean_note(was); return; }	// (1.3: the VFO comes up clean)
	case 8: { int z = radio_zone(), zc = zone_count();
		for (int k = 0; k < zc; k++) { z = (z + 1) % zc; if (zone_len(z)) break; }
		radio_select(z, 0); { char t[80], *p = put_s(t, "Zone "); strncpy(p, zone_name(z), 16); p[16] = 0; toast(t); }
		if (screen == S_HOME) home_draw();
		return; }
	case 9: ui_setting(SET_POWER)->v = (uint8_t)((ui_setting(SET_POWER)->v + 1) % 3); settings_apply(SET_POWER);
		{ char t[80], *p = put_s(t, "TX power "); put_s(p, v_pow[ui_setting(SET_POWER)->v]); toast(t); } return;
	case 10: key_lock = !key_lock; status_bar(); toast(key_lock ? "Keys locked: hold Back or this key to unlock" : "Keys unlocked"); return;	// 1.5: the same key unlocks
	case 11: dual_set(!radio_dual_on()); toast(radio_dual_on() ? "Dual watch on" : "Dual watch off"); if (screen == S_HOME) home_draw(); return;
	case 12: open_app(A_TEXT); return;
	case 13: open_app(A_GPS); return;
	case 14: open_app(A_WEATHER); return;
	case 15: open_app(A_FIND); return;
	case 16: quick_open(); return;	// (PR #153)
	}
}
static int pend_key, pend_fired, k11_bypass;
static uint32_t pend_ms;
static int long_setting(int k)
{
	if (k == K_SK1) return SET_SK1L;
	if (k == K_SK2) return SET_SK2L;
	if (screen != S_HOME) return -1;	// P1 / P2 held: only on the home screen (lists use them)
	return k == K_P1 ? SET_P1L : k == K_P2 ? SET_P2L : -1;
}
static void ui_key2(int k);
static int keys11_key(int k)		// 1: this key is handled (or waits to see whether it is held)
{
	if (k11_bypass) return 0;
	if (pend_key) return k == pend_key;	// its auto-repeat while held
	int ls = long_setting(k);
	if (ls >= 0 && ui_setting(ls)->v) { pend_key = k; pend_fired = 0; pend_ms = 0; return 1; }
	// 1.3: SK1 held with no hold job set. On the VFO: straight back to the channels, from any mode. On a channel, with
	// another zone in channel mode to go to: that zone (zone to zone without stepping through every channel). The
	// press then acts when the key is let go; with nothing to hold for it acts at once, as before
	if (k == K_SK1 && ls >= 0 && screen == S_HOME && (radio_is_vfo() || radio_zone_ch_other()) && !ui_setting(SET_SK1K)->v && !home_entry.frequency[0] && !home_entry.channel[0]) { pend_key = k; pend_fired = 0; pend_ms = 0; return 1; }
	if (k == K_SK1 && ui_setting(SET_SK1K)->v && screen == S_HOME) { key_action(ui_setting(SET_SK1K)->v); return 1; }
	return 0;
}
static void pttb_begin(void);
static void pttb_end(void);
static void keys11_tick(uint32_t ms)
{
	if (!pend_key) return;
	if (raw_key == pend_key) {
		pend_ms += ms;
		if (pend_ms >= 700 && !pend_fired) {
			int ls = long_setting(pend_key); pend_fired = 1;
			if ((pend_key == K_SK1 || pend_key == K_SK2) && ls >= 0 && ui_setting(ls)->v == ACT_PTTB) pttb_begin();	// (PR #204)
			else if (ls >= 0 && ui_setting(ls)->v) key_action(ui_setting(ls)->v);
			else if (pend_key == K_SK1 && screen == S_HOME && radio_is_vfo()) { if (rv.scan) radio_scan(0); to_channels(); home_draw(); if (!radio_is_vfo()) ch_note(); }	// 1.3
			else if (pend_key == K_SK1 && screen == S_HOME && radio_zone_ch_jump()) { home_draw(); ch_note(); }
		}
		return;
	}
	int k = pend_key; pend_key = 0;
	if (pend_fired) {
		int ls = long_setting(k);
		if ((k == K_SK1 || k == K_SK2) && ls >= 0 && ui_setting(ls)->v == ACT_PTTB) pttb_end();
		return;
	}
	// 1.1.2: a quick SK1 press does the "SK1 key" action when one is set, also with an "SK1 hold" action (it fell back
	// to the default job then, whatever SK1 key said)
	if (k == K_SK1 && ui_setting(SET_SK1K)->v && screen == S_HOME) { key_action(ui_setting(SET_SK1K)->v); return; }
	k11_bypass = 1; ui_key2(k); k11_bypass = 0;	// let go quickly: the key's normal job
}

#include "ssdv.h"

static void app_draw(void) { ui_app_draw(app_id, &active_list); }

void ui_switch_app_view(ui_app_t app) { app_id = app; }
void ui_enter_app_view(ui_app_t app) { screen = S_APP; app_id = app; }

void ui_prepare_call_interrupt(void)
{
	if (screen != S_APP) return;
	radio_decoders(0);
	if (app_id == A_SCOPE || app_id == A_HUNT) scope_stop();
	if (app_id == A_TEXT) radio_text_listen(0);
	if (app_id == A_SONDE) sonde_ui_leave();
	if (app_id == A_ISM433) ism_ui_leave();
}


void open_app(ui_app_t id)
{
	fm_reset_view(); msgs_reset_origin();	// (EA7JRS: MESSAGES sets it again after)
	if (screen == S_APP && app_id == A_GW && id != A_GW) gw_leave();
	if (screen == S_APP && app_id == A_SSDV && id != A_SSDV) ssdv_leave();
	if (screen == S_APP && app_id == A_SSTV && id != A_SSTV) { radio_decoders(0); sstv_leave(); }	// (EA7JRS)
	if (screen == S_APP && app_id == A_SONDE && id != A_SONDE) sonde_ui_leave();
	if (screen == S_APP && app_id == A_ISM433 && id != A_ISM433) ism_ui_leave();
	if ((id == A_SONDE || id == A_ISM433) && fm_playing()) fm_toggle();
	screen = S_APP;
	app_id = id;
	if (id == A_SONDE) { sonde_ui_open(); return; }
	if (id == A_ISM433) { ism_ui_open(); return; }
	if (id == A_CHANNELS) channels_open(radio_zone());
	if (id == A_ZONES) zones_open();
	ysf_wx_list = 0; if (id == A_WIRESX) wiresx_open();	// (EA7JRS: its rooms' list shares the scope's waterfall)
	if (id == A_SCOPE) scope_app_open();
	if (id == A_HUNT) hunt_open();
	if (id == A_TEXT) { radio_text_listen(1); led_unread &= (uint8_t)~2; unread_txt = 0; }
	if (id == A_CHATS) { chats_enter(); led_unread &= (uint8_t)~2; unread_txt = 0; }
	if (id == A_RECENT || id == A_CALL) { led_unread &= (uint8_t)~8; missed_calls = 0; }	// 1.6: the missed calls seen
	if (id == A_MSGS || id == A_INBOX) { led_unread &= (uint8_t)~2; unread_txt = 0; }	// 1.6: MESSAGES (PR #133) shows the DMR texts too: the top bar's message icon goes
	if (id == A_GAME) games_open();
	if (id == A_TOOLS) tools_list();
	if (id == A_CB) cb_open();
	if (id == A_TONE) tone_open();
	if (id == A_WEATHER) weather_open();
	if (id == A_REPEAT) repeaters_open();
	if (id == A_APRS) { aprs_open(); led_unread &= (uint8_t)~1; }
	if (id == A_PAGER) { pager_open(); led_unread &= (uint8_t)~4; }
	if (id == A_SSTV) sstv_open();
	if (id == A_CONTACTS) contacts_open();
	if (id == A_WAYPT) waypt_open();	// 1.7: the list of your waypoints
	if (id == A_SAT) sats_launch(&active_list);
	if (id == A_RECENT) recent_open();
	if (id == A_FIND) find_open();
	if (id == A_VOR) vor_open();
	if (id == A_FCOUNT) fcount_open();
	app_draw();
}

static void scope_off_for_tx(void) { if (screen == S_APP && (app_id == A_SCOPE || (app_id == A_HUNT && hunt_is_sweeping()))) { scope_stop(); screen = S_HOME; home_draw(); } }


static int light_home;		// the flashlight came from home (SK2): back there

static void sk2_action(void)		// Settings > SK2 key
{
	switch (ui_setting(SET_SK2)->v) {
	case 1: light_home = screen == S_HOME; open_app(A_LIGHT); return;
	case 2: radio_monitor(!radio_monitoring()); toast(radio_monitoring() ? "Monitor on" : "Monitor off"); if (screen == S_HOME) home_pills(); return;
	case 3: if (screen != S_HOME) { screen = S_HOME; home_draw(); } radio_scan(!radio_scanning()); home_live(); return;
	case 4: open_app(A_CALL); return;
	case 5: open_app(A_SMETER); return;
	case 6: toast(radio_roam_now() ? "Looking for a repeater" : "Roaming: on a DMR repeater channel"); return;	// EA7JRS (#66)
	case 7: open_app(A_SONDE); return;
	default: fm_button(); return;
	}
}
void ui_leave_app(void)
{
	radio_decoders(0);
	if (app_id == A_SSTV) { sstv_leave(); }	// (EA7JRS)
	if (app_id == A_APRS) aprs_restore();	// 1.1.3
	if (app_id == A_PAGER) pager_restore();	// 1.2
	if (app_id == A_SSDV) ssdv_leave();	// APRS+ (EA7JRS)
	if (app_id == A_HUNT) hunt_leave();
	if (app_id == A_SCOPE) scope_stop();
	if (app_id == A_TEXT) radio_text_listen(0);
	if (app_id == A_SONDE) sonde_ui_leave();
	if (app_id == A_ISM433) ism_ui_leave();
	screen = S_APPS; apps_draw();
}

static void app_key(int k)
{
	if (app_id == A_KEYTEST) { keytest_key(k); return; }
	if (app_id == A_CALL) { call_key(k); return; }
	if (app_id == A_WXALERT) { weather_alert_dismiss(); return; }
	if (app_id == A_CHEDIT) { ched_key(k); return; }
	if (app_id == A_ZONES && zones_edit_key(k)) return;
	if (app_id == A_NUMENT) { nument_key(k); return; }
	if (k == K_BACK && app_id == A_FIND && find_back()) return;
	if (k == K_BACK && app_id == A_VOR && vor_back(&active_list)) return;
	if (k == K_BACK && app_id == A_WEATHER && weather_back()) return;
	if (k == K_BACK && (app_id == A_FIND || app_id == A_VOR || app_id == A_FCOUNT || app_id == A_TRACKAPP)) {
		if (app_id == A_VOR) vor_leave();
		if (app_id == A_FCOUNT) fcount_leave();
		open_app(A_TOOLS);
		return;
	}
	if (k == K_SK2 && !(app_id == A_GAME && games_playing())) { sk2_action(); return; }
	if (k == K_BACK && app_id == A_GAME && games_back()) return;
	if (k == K_BACK && app_id == A_FM && fm_back()) return;
	if (k == K_BACK && app_id == A_P25 && p25_back()) return;
	if (k == K_BACK && app_id == A_INBOX && inbox_back()) return;	// EA7JRS
	if (k == K_BACK && app_id == A_CHATS && chats_back()) return;
	if (k == K_BACK && app_id == A_CHANNELS && channels_back()) return;
	if (k == K_BACK && app_id == A_CONTACTS && contacts_back()) return;
	if (k == K_BACK && app_id == A_SAT && sats_back(&active_list)) return;
	if (k == K_BACK && app_id == A_PAGER && pager_back()) return;
	if (app_id == A_SSTV && sstv_key(k)) return;	// typing its frequency
	if (k == K_BACK && app_id == A_APRS && aprs_back_key()) return;
	if (k == K_BACK && app_id == A_SONDE && sonde_ui_back()) return;
	if (k == K_BACK && app_id == A_ISM433 && ism_ui_back()) return;
	if (app_id == A_LIGHT) { gfx_clear(C_BG); backlight(1); if (light_home) { light_home = 0; screen = S_HOME; home_draw(); } else open_app(A_TOOLS); return; }	// any key: the light off (the white border too)
	if (app_id == A_CLOCK && clock_confirm_key(k)) return;
	if (k == K_BACK) {
		if (app_id == A_DMRCHK || app_id == A_P25) { dvapps_back(app_id); return; }	// EA7JRS: back to DV
		if (app_id == A_RADIOCHK || app_id == A_RSSI || app_id == A_TONE || app_id == A_REF || app_id == A_CLONE || app_id == A_SMETER) { if (app_id == A_TONE) tone_leave(0); open_app(A_TOOLS); return; }
		if (app_id == A_MORSE) { if (!morse_back()) open_app(A_TOOLS); return; }
		if (app_id == A_WAYPT) { if (!waypt_back()) open_app(A_TOOLS); return; }	// 1.7: a point, typing: back to the list first
		if (app_id == A_DTMF) { if (!dtmf_back()) open_app(A_TOOLS); return; }
		if (app_id == A_WIRESX) { if (!wiresx_back()) dvapps_back(A_WIRESX); return; }
		if (msgs_should_return(app_id)) { msgs_back(app_id); return; }	// EA7JRS: back to MESSAGES
		if (app_id == A_GW) { if (!gw_back()) dvapps_back(A_GW); return; }
		if (app_id == A_SSDV || app_id == A_SSTV) { images_back(app_id); return; }	// EA7JRS (PR #123): back to IMAGES
		if (app_id == A_NET) { open_app(A_TOOLS); return; }
		if (app_id == A_CHANNELS && zone_count() > 1) { open_app(A_ZONES); return; }
		ui_leave_app(); return;
	}
	ui_app_key(app_id, &active_list, k);
}

// ---- dispatch ----
void ui_init(void)
{
	memset(&rv, 0, sizeof rv);
	rv.ts = 1; rv.cc = 1; rv.tg = 91; strcpy(rv.tg_name, "WORLDWIDE");
	settings_restore();
	{ unsigned q = xbits(150, 1, 4); if (q < 1 || q > 10) { xbits_set(150, 1, 4, (uint32_t)ui_setting(SET_SQ)->v + 1u); settings_dirty(); } }	// 1.8: B's squelch starts as A's
	ui_crypt_apply();
	aprs_ui_init(&active_list);
	ui_seed_contacts();
	waypts_load();			// 1.7: your waypoints (the three of 1.6 come over once)
	{ extern void msgkeep_load(void) __attribute__((weak)); if (msgkeep_load) msgkeep_load(); }	// 1.8: the messages kept over power-off (radio only)
	sats_init();
	fm_init();
	{ uint32_t sys[4]; int n = 0;			// P25 trunking: the systems to scan
	  for (int i = 0; i < 4; i++) { uint32_t h = 0; for (int b = 0; b < 4; b++) h = h << 8 | saved.x[4 + 4 * i + b]; if (h) sys[n++] = h; }
	  radio_trunk_systems(sys, n); }
	if (saved.v[0] != 0xFF && (saved.v[20] | saved.v[21] | saved.v[22] | saved.v[23]))	// P25 transmit: NAC, talk group
		radio_set_p25((uint16_t)(saved.v[20] << 8 | saved.v[21]), (uint16_t)(saved.v[22] << 8 | saved.v[23]));
	dual_init();
	rv.battery = 0; rv.battery_raw = -1; rv.hour = 12; rv.minute = 0;
	clock_init();	// (a time set before: the simulator's SIM_RTC)
	screen = S_HOME;
	launcher_reset_selection();
	if (pin_enabled()) { screen = S_PIN; pin_begin(0); }	// the power-on PIN first
}

ui_screen_t ui_screen_current(void) { return screen; }
int ui_is_app(ui_app_t app) { return screen == S_APP && app_id == app; }
void ui_home_update_name(void) { home_name(); }
void ui_repaint_app(void (*draw)(int full)) { redraw_soft = 1; draw(1); redraw_soft = 0; }
int ui_app_repainting(void) { return redraw_soft; }
void ui_open_home(void) { screen = S_HOME; home_draw(); }
void ui_open_apps(void) { screen = S_APPS; apps_draw(); }
void ui_open_settings(void) { screen = S_SETTINGS; settings_draw(); }
void ui_open_settings_root(void) { settings_reset_view(); ui_open_settings(); }
void ui_show_number_entry(void) { screen = S_APP; app_id = A_NUMENT; nument_draw(); }
void ui_show_weather_alert(void) { screen = S_APP; app_id = A_WXALERT; weather_alert_draw(); }
void ui_open_about(void) { screen = S_ABOUT; about_draw(); }

void ui_refresh(void) { if (screen == S_HOME) home_draw(); else ui_redraw(); }
// CAT (MD): the VFO's mode as Settings > Mode sets it (0 FM, 9 SSB, 10 AM); 0 if not on the VFO
int ui_cat_mode(int v) { if (!radio_is_vfo() || v < 0 || v > 10) return 0; if (ui_setting(SET_MODE)->v != v) { ui_setting(SET_MODE)->v = (uint8_t)v; settings_apply(SET_MODE); } return 1; }
void ui_redraw(void)
{
	switch (screen) {
	case S_HOME: home_draw(); break;
	case S_APPS: apps_draw(); break;
	case S_SETTINGS: settings_draw(); break;
	case S_ABOUT: about_draw(); break;
	case S_APP: app_draw(); break;
	case S_PIN: pin_draw(); break;
	case S_PC: pc_progress_redraw(); break;
	}
}

static void scope_off_for_tx(void);

// (thiccnugget, PR #204) SK1 hold / SK2 hold = PTT B: from 0.7 s until release, talk on side B. A short press stays the
// key's own job
int pttb_hold;
static void pttb_begin(void)
{
	int ok;
	if ((screen == S_PIN && pin_requires_unlock()) || rv.tx || pttb_hold) return;
	radio_wake();
	if (side_b_now()) {
		if (fm_playing()) fm_toggle();
		scope_off_for_tx();
		ok = radio_ptt(1);
	} else if (saved.x[140] != 0xB1) {
		toast("Side B is not set");
		return;
	} else {
		if (fm_playing()) fm_toggle();
		scope_off_for_tx();
		ok = radio_ptt_other(1);
	}
	if (!ok) { toast(radio_tx_why()); return; }
	pttb_hold = 1;
	if (screen == S_HOME) home_live();
	else toast("TX B");
}
static void pttb_end(void)
{
	if (!pttb_hold) return;
	pttb_hold = 0;
	if (side_b_now()) { if (rv.tx) radio_ptt(0); }
	else radio_ptt_other(0);
	if (screen == S_HOME) home_live();
}

// PTT latch (Settings): one press starts, the next stops; only with a TX limit set, so it never talks for ever
static int latch_on(void) { return ui_setting(SET_LATCH)->v && ui_setting(SET_TOT)->v; }
void ui_ptt(int down)
{
	if (pttb_hold) return;		// (PR #204) side B's key owns this transmission
	if (down) radio_wake();
	if (screen == S_PIN && pin_requires_unlock()) return;		// locked until the PIN
	if (screen == S_APP && (app_id == A_SONDE || app_id == A_ISM433)) { if (down) toast("RX only"); return; }
	if (latch_on()) { if (!down) return; down = !rv.tx; }
	if (down) {
		if (fm_playing()) fm_toggle();		// broadcast FM pauses for a transmission
		scope_off_for_tx();
		if (!radio_ptt(1)) { toast(radio_tx_why()); return; }
	} else {
		if (!rv.tx) return;
		radio_ptt(0);
	}
	if (screen == S_HOME) { home_live(); }
	else if (down && !(screen == S_APP && (app_id == A_CALL || app_id == A_DMRCHK))) toast("Transmitting");
	if (down) { const char *n = bandplan_note(ui_region(), radio_tx_hz(), radio_digital() ? BP_DV : BP_FM, radio_digital() ? 0 : rv.wide); if (n) toast(n); }	// the band plan: a note, it goes anyway
}
// 1.3: the first time a signal shows up muted by the tone or code on a frequency: what that is and how to hear it
static void blocked_note(void)
{
	static uint32_t told_hz;
	if (!rv.blocked || rv.scan || screen != S_HOME || told_hz == rv.hz || active_toast.remaining_ms) return;
	told_hz = rv.hz;
	char t[80], *p = put_s(t, radio_tone() & 0x8000 ? "Muted: signal without code " : "Muted: signal without tone ");
	p = put_tone(p, radio_tone());
	put_s(p, "\nHold * to hear it");
	toast(t);
}
// The band plan of the region as a note (bandplan.c; Copyright (C) 2026 Manuel - EA7JRS): once each time the transmit
// frequency comes into a segment that is not for this mode (FM voice, or digital voice on a digital channel), on the
// home screen, and again on PTT. Nothing is stopped: band plans are voluntary in most countries
static const char *plan_note_of(void)
{
	if (!rv.tx_hz || rv.am || rv.mode == 9) return 0;		// receive only, AM, SSB
	return bandplan_note(ui_region(), rv.tx_hz, radio_digital() ? BP_DV : BP_FM, radio_digital() ? 0 : rv.wide);
}
static void plan_note(void)
{
	static char told[96];
	if (rv.scan || rv.tx || screen != S_HOME || active_toast.remaining_ms) return;
	const char *n = plan_note_of();
	if (!n) { told[0] = 0; return; }
	if (!strcmp(n, told)) return;
	strcpy(told, n);
	toast(n);
}
void home_live(void) { home_name(); home_freq(); home_pills(); home_meter(); home_info(); blocked_note(); plan_note(); }

// 1.3: a frequency typed or jumped to, and the VFO entered from a channel, start clean: no offset, tone or code left
// over from the last repeater or satellite. They stayed on before: a typed 462.5625 was sent 5 MHz up, and a leftover
// tone kept the speaker shut on every frequency after it. What is set after arriving stays until the next jump
// (Up / Down keep it). A message says so when something was turned off.
int vfo_clean(void)		// what was on: 1 an offset, 2 a tone or code
{
	int was = radio_vfo_extras();
	static const uint8_t rows[] = { SET_OFFS, SET_TONE, SET_DCS, SET_RTONE, SET_RDCS };
	for (unsigned i = 0; i < sizeof rows; i++) if (ui_setting(rows[i])->v) { ui_setting(rows[i])->v = 0; settings_apply(rows[i]); }
	radio_set_offset(0); radio_set_tone(0); radio_set_rtone(0);	// (a satellite's split and tone are not in the rows)
	return was;
}
void vfo_clean_note(int was)		// said once the screen is drawn
{
	if (was) toast(was == 3 ? "Offset and tone turned off" : was == 1 ? "Offset turned off" : "Tone turned off");
}
#ifdef WAVEX_NORPT
void ui_clean_start(void)	// a personal build kept clean (radio.c): the VFO's offset, tone and code off, no automatic offset
{
	vfo_clean();
	ui_setting(SET_AUTOOFS)->v = 0; settings_apply(SET_AUTOOFS);
}
#endif
// ARS, the automatic repeater shift: the usual repeater split of a VFO frequency, as an index of the Offset row's
// values (0: none), by the band plan of the region. Region 1 (the IARU plan): 2 m outputs 145.600-145.7875 MHz,
// -600 kHz; 70 cm outputs 438.650-439.425 MHz, -7.6 MHz, 434.600-434.9875 MHz, -1.6 MHz (inputs 433.000-433.375), and 430.025-430.375 MHz, +1.6 MHz (where a country uses
// them). Region 2, the US plan: 145.1-145.5 and 146.61-147.0 MHz -600 kHz, 147.0-147.4 MHz +600 kHz, 442-445 MHz
// +5 MHz, 447-450 MHz -5 MHz. Region 3: only the 2 m splits it shares with the US plan (146.61-147.4 MHz, as in
// Australia and New Zealand); its 70 cm splits differ from country to country.
static int auto_offs(int region, uint32_t hz)
{
	if (region == 1) {
		if (hz >= 145600000 && hz < 145800000) return 2;	// -600k
		if (hz >= 438650000 && hz < 439437500) return 6;	// -7.6M
		if (hz >= 430025000 && hz < 430387500) return 7;	// +1.6M
		if (hz >= 434600000 && hz < 434993750) return 8;	// -1.6M
		return 0;
	}
	if (hz >= 146610000 && hz < 147000000) return 2;	// -600k
	if (hz >= 147000000 && hz < 147400000) return 1;	// +600k
	if (region == 3) return 0;
	if (hz >= 145100000 && hz < 145500000) return 2;	// -600k
	if (hz >= 442000000 && hz < 445000000) return 3;	// +5M
	if (hz >= 447000000 && hz < 450000000) return 4;	// -5M
	return 0;
}
static uint8_t ars_set;		// the offset ARS put on the VFO (0: none): taken off again when the VFO leaves the repeater range
// ARS as the VFO moves with Up / Down: the split of the new frequency, or none past the repeater range when ARS put
// it (an offset set by hand stays). It says so when the offset changes
static void ars_step(void)
{
	if (!ui_setting(SET_AUTOOFS)->v || !radio_is_vfo()) return;
	int o = auto_offs(ui_region(), rv.hz), cur = ui_setting(SET_OFFS)->v;
	if (o == cur || (!o && cur != ars_set)) return;
	ui_setting(SET_OFFS)->v = (uint8_t)o; settings_apply(SET_OFFS); ars_set = (uint8_t)o;
	toast(o ? v_offs[o] : "Offset turned off");
}
static void entry_done(void)
{
	uint32_t v = 0; int n = 0;
	for (; home_entry.frequency[n]; n++) v = v * 10 + (uint32_t)(home_entry.frequency[n] - '0');
	for (int i = n; i < 7; i++) v *= 10;		// 146 -> 146.0000, 14652 -> 146.5200
	uint32_t hz = home_entry.wide ? v * 1000 : v * 100;	// (1296 -> 1296.000)
	home_entry.frequency[0] = 0; home_entry.wide = 0;
	if (hz >= 16000000 && hz <= rf_rx_max()) {
		int was = vfo_clean(), o = 0;
		radio_vfo(hz);
		if (ui_setting(SET_AUTOOFS)->v) {		// ARS, the automatic repeater shift: the usual split for where it is (the band plan of its region)
			o = auto_offs(ui_region(), hz);
			ui_setting(SET_OFFS)->v = (uint8_t)o; settings_apply(SET_OFFS); ars_set = (uint8_t)o;
			if (o) toast(v_offs[o]);
		}
		if (!o) vfo_clean_note(was);
	}
	else toast("Out of range");
	home_live();
}

// 1.1.3: a channel number typed in channel mode: it goes as soon as another digit couldn't make a channel of this zone
static int chn_value(void) { int v = 0; for (int i = 0; home_entry.channel[i]; i++) v = v * 10 + home_entry.channel[i] - '0'; return v; }
static int chn_full(void) { return (int)strlen(home_entry.channel) >= 4 || chn_value() * 10 > zone_len(radio_zone()); }
static void chn_done(void)
{
	int v = chn_value(), z = radio_zone();
	home_entry.channel[0] = 0;
	if (v >= 1 && v <= zone_len(z)) radio_select(z, v - 1);
	else { char t[80], *p = put_s(t, "No channel "); put_u(p, (uint32_t)v, 1, ' '); toast(t); }
	home_live();
}
static void home_key(int k)
{
	if (home_entry.channel[0]) {		// 1.1.3: typing a channel number
		int n = (int)strlen(home_entry.channel);
		if (k >= K_0 && k <= K_9 && n < 4) { home_entry.channel[n] = (char)('0' + k - K_0); home_entry.channel[n + 1] = 0; if (chn_full()) chn_done(); else home_freq(); }
		else if (k == K_HASH || k == K_OK) chn_done();
		else if (k == K_BACK) { home_entry.channel[n - 1] = 0; home_freq(); }
		else if (k == K_STAR) { strcpy(home_entry.frequency, home_entry.channel); home_entry.channel[0] = 0; home_freq(); }	// a frequency instead
		return;
	}
	if (home_entry.frequency[0]) {			// typing a frequency
		int n = (int)strlen(home_entry.frequency);
		if (k >= K_0 && k <= K_9 && n < 7) { home_entry.frequency[n] = (char)('0' + k - K_0); home_entry.frequency[n + 1] = 0; if (n + 1 == 7) entry_done(); else home_freq(); }
		else if (k == K_HASH || k == K_OK) entry_done();
		else if (k == K_BACK) { home_entry.frequency[n - 1] = 0; if (!home_entry.frequency[0]) home_entry.wide = 0; home_freq(); }
		else if (k == K_STAR && rf_rx_max() > 1000000000u && n <= 4) { home_entry.wide = !home_entry.wide; home_freq(); }	// 1000 MHz and up
		return;
	}
	switch (k) {
	case K_OK: screen = S_APPS; apps_draw(); return;
	case K_UP: case K_DOWN:
		if (rv.scan) { radio_scan_skip(k == K_UP ? 1 : -1); home_live(); return; }	// scanning: on to the next, this way
		{ int z0 = radio_zone(), v0 = radio_is_vfo();
		  radio_step(k == K_UP ? 1 : -1);
		  if (v0) ars_step();			// ARS follows the VFO (EA7JRS)
		  home_live();
		  if (!v0 && radio_zone() != z0) ch_note(); }	// 1.3: channel mode went on into the next ticked zone
		return;
	case K_P1: case K_P2:
		rv.sq = (uint8_t)(k == K_P2 ? (rv.sq < 9 ? rv.sq + 1 : 9) : (rv.sq ? rv.sq - 1 : 0));
		ui_setting(SET_SQ)->v = rv.sq; settings_apply(SET_SQ);	// 1.1.3: kept across power-off (it wasn't)
		home_pills();
		if (radio_sq_now() != rv.sq) toast("This channel has its own squelch");	// 1.1.3: per-channel squelch wins
		return;
	case K_HASH: radio_scan(!radio_scanning()); home_live(); return;	// # scans (the SCAN pill shows it), as on the UV-32
	case K_BACK: if (rv.scan) { radio_scan(0); home_live(); } return;	// 1.7 (PR #180, EA7JRS): Back stops the scan where it is, as PTT does
	case K_STAR:
		if (rv.scan) {		// *: this one out until power-off; * again within 3 s: for good (1.3)
			if (skip_ms < 3000) { skip_ms = 999999; toast(radio_scan_skip_last() ? "Left out of scans for good" : "Skipped until off only"); return; }
			skip_ms = 0;
			radio_scan_lockout(); home_live(); toast("Skipped. * again: for good");
			return;
		}
		dual_star_arm(); return;		// * : A/B on release, monitor when held (star_tick)
	case K_SK1: mode_button(); return;
	case K_SK2:			// DMR, after a group call: talk back to that talk group (else the FM radio)
		if (rv.mode == 1 && dmr_call.dst && dmr_call.group && radio_is_vfo()) {
			int ts = dmr_call.ts ? dmr_call.ts : ui_setting(SET_TS)->v + 1;
			radio_set_dmr(1, ui_setting(SET_CC)->v, ts, dmr_call.dst);
			char t[80], *p = put_s(t, "Talking to TG "); put_u(p, dmr_call.dst, 1, ' '); toast(t); home_live(); return;
		}
		sk2_action(); return;
	case K_SK1 + 100: return;
	}
	if (k >= K_0 && k <= K_9) {
		if (rv.scan) radio_scan(0);
		if (!radio_is_vfo() && zone_len(radio_zone()) > 1) {	// 1.1.3: channel mode: a channel number (* turns it into MHz)
			home_entry.channel[0] = (char)('0' + k - K_0); home_entry.channel[1] = 0;
			if (chn_full()) chn_done(); else home_freq();
			return;
		}
		home_entry.frequency[0] = (char)('0' + k - K_0); home_entry.frequency[1] = 0; home_freq();
	}
}

static uint32_t burst_ms;
// The channel knob: Up / Down everywhere (the next channel, the VFO by its step, a list's row, a setting), except
// the FM radio, where it tunes 0.1 MHz a click as P1 / P2 do
void ui_knob_n(int n)	// PR #245 (wvunderground): the first click the usual way (lock, dual watch, apps), on the VFO the rest at once
{
	int d = n > 0 ? 1 : -1, m = n * d;
	uint32_t hz0 = rv.hz; int vfo0 = radio_is_vfo();
	ui_knob(d);
	if (m > 1 && screen == S_HOME && !home_entry.frequency[0] && !home_entry.channel[0] && !rv.scan && vfo0 && radio_is_vfo() && rv.hz != hz0) {
		radio_vfo_steps(d * (m - 1)); ars_step(); home_live();
		return;
	}
	for (int i = 1; i < m; i++) ui_knob(d);
}
void ui_knob(int dir)
{
	if (screen == S_APP && app_id == A_FM) ui_key(dir > 0 ? K_P2 : K_P1);
	else if (screen == S_APP && app_id == A_SCOPE) ui_key(dir > 0 ? K_HASH : K_STAR);	// the scope's marker
	else if (screen == S_APP && app_id == A_ISM433) ism_ui_knob(dir);
	else ui_key(dir > 0 ? K_UP : K_DOWN);
}

// 1.3: what a crash shows (board.c's trap calls it, the interrupts off): which exception and where, for a report.
// Nothing of the interface's state is used: the colours and places are fixed.
void ui_crash_screen(uint32_t vec, uint32_t pc)
{
	static const char hx[] = "0123456789ABCDEF";
	const color_t bk = RGB(0, 0, 0), dim = RGB(170, 180, 190);
	char t[80], *p;
	gfx_fill(0, 0, 240, 320, bk);
	gfx_text_c(&f_med, SAFE_W / 2, 56, "WaveX stopped", RGB(255, 69, 58), bk);
	p = put_s(t, "Error "); p = put_u(p, vec, 1, ' '); p = put_s(p, " at ");
	for (int i = 28; i >= 0; i -= 4) *p++ = hx[(pc >> i) & 15];
	*p = 0;
	gfx_text_c(&f_small, SAFE_W / 2, 104, t, RGB(255, 255, 255), bk);
	gfx_text_c(&f_tiny, SAFE_W / 2, 130, "WaveX " WAVEX_VERSION, dim, bk);
	gfx_text_c(&f_small, SAFE_W / 2, 170, "Turn the radio off", RGB(255, 255, 255), bk);
	gfx_text_c(&f_small, SAFE_W / 2, 192, "and on again", RGB(255, 255, 255), bk);
	gfx_text_c(&f_tiny, SAFE_W / 2, 240, "A photo of this screen helps", dim, bk);
	gfx_text_c(&f_tiny, SAFE_W / 2, 257, "us fix it: wavexradio.com", dim, bk);
}

void ui_key(int k)
{
	idle_key_ms = 0; led_emerg_rx = 0;
	radio_wake();
	if (screen == S_PIN) {
		switch (pin_key(k)) {
		case PIN_CANCEL: screen = S_SETTINGS; settings_draw(); break;
		case PIN_SAVED: screen = S_SETTINGS; settings_draw(); toast("PIN set"); break;
		case PIN_UNLOCKED: ui_open_home(); break;
		case PIN_STAY: break;
		}
		return;
	}
	if (screen == S_PC) { pc_progress_key(&screen); return; }	// 1.3.1: a key while the PC works does nothing; after, back
	if (k != K_PTT && !rv.tx) radio_b_back();	// 1.8: also during a short look at B (#241)	// dual watch had side B on the receiver: a key is for side A
	ui_key2(k);
	if (theme_redraw) { theme_redraw = 0; ui_redraw(); }
}
static void ui_key2(int k)
{
	if (rv.tx) {				// while transmitting: SK1 sends a 1750 Hz burst (repeater access)
		// 1.5 (video: talking hands-free in a call, P2 started it and nothing stopped it but the power knob): the
		// Call app keeps its keys while it transmits: P2 back to listening, P1 mute, Back / OK end the call
		if (screen == S_APP && app_id == A_CALL && (k == K_P1 || k == K_P2 || k == K_BACK || k == K_OK)) { call_key(k); return; }
		if (k == K_SK1) { radio_burst(1); burst_ms = 1000; toast("1750 Hz"); }
		else if ((k >= K_0 && k <= K_9) || k == K_STAR || k == K_HASH) {	// FM: the key's DTMF digit on the air
			char ch = k == K_STAR ? '*' : k == K_HASH ? '#' : (char)('0' + k - K_0);
			if (radio_dtmf(ch)) { char t[8] = "DTMF  "; t[5] = ch; toast(t); }
		}
		return;
	}
	if (key_lock) {				// 1.5: a key whose hold job is Key lock unlocks too, held again
		int ls = long_setting(k);
		if (ls >= 0 && ui_setting(ls)->v == 10 && keys11_key(k)) return;
		if (ls >= 0 && (k == K_SK1 || k == K_SK2) && ui_setting(ls)->v == ACT_PTTB && keys11_key(k)) return;	// (PR #204)
		if (k != K_BACK) toast(ls >= 0 && ui_setting(ls)->v == 10 ? "Hold it to unlock" : "Hold Back to unlock");
		return;
	}
	if (keys11_key(k)) return;
	switch (screen) {
	case S_HOME: home_key(k); break;
	case S_APPS: apps_key(k); break;
	case S_SETTINGS: settings_key(k); break;
	case S_ABOUT: if (k == K_BACK) { screen = S_SETTINGS; settings_draw(); } break;
	case S_APP: app_key(k); break;
	case S_PIN: case S_PC: break;	// handled before normal key dispatch
	}
}

// A new text with the Text app closed: an iPhone-style banner across the top, as the UV-32 shows it (the
// Messages icon, MESSAGES, "now", the sender and the text); it goes after five seconds (the toast's redraw)
static void text_banner(const char *msg, uint32_t from, int dmr)	// (dmr: a DMR ID, shown with its callsign when known)
{
	const color_t bg = C_GROUP;
	char t[80], *p;
	gfx_round(2, 2, SAFE_W - 4, 76, 16, bg, C_BG);
	gfx_round(12, 10, 26, 26, 7, C_GREEN, bg);
	gfx_icon(15, 13, icons_small[IC_CHAT], ICON_SMALL, C_WHITE, C_GREEN);
	gfx_text(&f_tiny, 46, 15, "MESSAGES", C_DIM, bg);
	gfx_text_r(&f_tiny, SAFE_W - 14, 15, "now", C_DIM, bg);
	p = put_s(t, "From "); if (dmr) put_caller(p, from, 0); else put_u(p, from, 1, ' ');
	gfx_text(&f_small, 14, 36, t, C_TEXT, bg);
	text_fit(&f_small, 14, 55, msg, C_DIM, bg, SAFE_W - 14);
	active_toast.remaining_ms = 5000;
	chime();
}

void ui_demo_banner(void) { text_banner("HI FROM THE UV-32, HOW ARE YOU DOING TODAY", 167, 0); }	// the simulator's picture

void ui_tick_start(uint32_t ms)
{
	sats_check_tuning();
	pc_progress_tick(&screen);
	if (ui_setting(SET_THEME)->v == 10) { static int was_up = -1; static uint16_t t; if (++t >= 3000 || was_up < 0) { t = 0; int d = sun_up(); if (d != was_up) { was_up = d; gfx_theme(d ? 9 : 10); ui_redraw(); } } }	// APRS+ auto: every 30 s
	if (ui_setting(SET_THEME)->v == 8) { static int was_day = -1; int d = rv.hour >= 7 && rv.hour < 19; if (d != was_day) { was_day = d; gfx_theme(d ? 3 : 0); ui_redraw(); } }	// Auto theme
	{ static uint32_t up_ms; if (up_ms < 2000 && (up_ms += ms) >= 2000 && ui_setting(SET_SCANBOOT)->v && !radio_scanning() && screen == S_HOME) { radio_scan(1); home_live(); } }	// Scan at start
}

void ui_tick_input_and_inbox(uint32_t ms)
{
	text_elapsed(ms);
	nument_tick();
	{ static uint8_t once; if (!once) { once = 1; if (saved.x[136] == 1) radio_dual(1); } }	// 1.3: dual watch as it was at power-off
	msgs_publish_clock(ms);
	keys11_tick(ms); dual_star_tick(ms, raw_key); gw_tick(ms); contacts_tick(ms); ssdv_tick(); ui_name_entry_tick(ms); channel_delete_elapsed(ms); trackapp_elapsed(ms); if (skip_ms < 999999) skip_ms += ms;
	weather_tick(ms); weather_alert_tick(ms); sleep11_tick(ms); pass_alarm_tick(ms);
}

void ui_tick_activity(uint32_t ms)
{
	dmrchk_tick(ms, ui_is_app(A_DMRCHK) && !active_toast.remaining_ms);
	if (ui_is_app(A_FCOUNT)) fcount_tick(ms);
	if (ui_is_app(A_VOR)) vor_tick(&active_list, ms);
	if (ui_is_app(A_TRACKAPP)) trackapp_refresh(ms);
	// 1.1.2: unlocking works on every screen (auto-lock can lock in a menu, where only Home took the hold: issue #54)
	if (raw_key == K_BACK && (screen == S_HOME || key_lock) && !lock_fired && (raw_ms += ms) >= 1500) {
		lock_fired = 1; key_lock = !key_lock;
		status_bar(); toast(key_lock ? "Keys locked" : "Keys unlocked");
	}
	if (screen == S_APP && app_id == A_GAME) games_tick(ms);
	if (screen == S_APP && app_id == A_TONE) tone_tick(ms); else radio_tone_find(0);	// (the finder only while its app is up)
	if (ui_is_app(A_SMETER)) smeter_tick(ms);
	  if (screen == S_APP && app_id == A_WAYPT) waypt_tick(ms);	// 1.7: the list's distances, the rose; second presses time out
	  if (screen == S_APP && app_id == A_WIRESX) wiresx_tick(ms);	// (PR #120: the node's answers and its rooms as they come)
	if (ui_is_app(A_NET)) net_view_refresh();
	if (ui_is_app(A_SONDE)) sonde_ui_tick(ms);
	if (ui_is_app(A_ISM433)) ism_ui_tick(ms);
	call_tick(ms);
}

void ui_tick_radio_feedback(uint32_t ms)
{
	hunt_guard_attenuator();
	if (radio_rpt_fail_take()) { beep_tone(660, 180); beep_tone(0, 60); beep_tone(330, 320); beep_done(); }	// the repeater didn't answer: two falling tones
	{ static uint32_t ok_ms; if (radio_rpt_ok_take()) { beep_quick(1320, 60); ok_ms = 1; }	// it answered: one short high beep (in TX)
	  else if (ok_ms && (ok_ms += ms) >= 400) { ok_ms = 0; voice_idle_check(); } }	// then the speaker off (dmr_poll doesn't while sending)
	{	// End beep: a short tone when a signal heard for a second or more ends; and a warning 10 s before the TX limit
		static uint32_t rx_ms; static int warned;
		if (rv.rx && !rv.tx) rx_ms += ms;
		else { if (rx_ms >= 1000 && !rv.tx && ui_setting(SET_ENDBEEP)->v) { beep_tone(1200, 70); beep_done(); } rx_ms = 0; }
		uint32_t lim = tot_s[ui_setting(SET_TOT)->v];
		if (!rv.tx) warned = 0;
		else if (lim && !warned && radio_tx_seconds() + 10 >= lim) { warned = 1; toast("TX limit in 10 s"); }
	}
	{ static uint32_t off_seq; if (dmr_offer_seq != off_seq) { off_seq = dmr_offer_seq; if (dmr_offer[0]) { char w[80], *q = put_s(w, "Channel shared: "); for (int i = 0; i < 14 && dmr_offer[i] && dmr_offer[i] != '|'; i++) *q++ = dmr_offer[i]; *q = 0; toast(w); chime(); } } }
	{	// Share position: 1 s after a DMR transmission ends, at most every 2 minutes
		static int was_tx; static uint32_t wait_ms, since_ms = 120000;
		if (since_ms < 120000) since_ms += ms;
		// (1.8 test10, wavex-uv32 #203: your own voice only. A text or a timed beacon counted too, and got a second
		// position to the talk group after it)
		if (rv.tx) { if (!radio_sending_data()) was_tx = rv.mode == 1; wait_ms = 0; }
		else if (was_tx && (wait_ms += ms) >= 1000) {
			was_tx = 0;
			if (ui_setting(SET_SHAREPOS)->v && since_ms >= 120000 && radio_share_position()) since_ms = 0;
		}
	}
}


void ui_tick_idle(uint32_t ms)
{
	hunt_detection_tick(ms);
	{	// Auto lock (Settings): the keys lock after this long without a key (PTT still works)
		static const uint32_t al[] = { 0, 60000, 120000, 300000, 600000 };
		idle_key_ms += ms;
		uint32_t lim = al[ui_setting(SET_AUTOLOCK)->v % 5];
		if (lim && !key_lock && idle_key_ms > lim && screen != S_PIN) { key_lock = 1; if (screen == S_HOME) { status_bar(); toast("Keys locked"); } }
	}
	morse_elapsed(ms); channel_name_elapsed(ms);
	morse_tick(ms);
	if (ui_is_app(A_RSSI)) graph_tick(ms);
#ifdef WAVEX_VOX
	settings_vox_tick(ms);
	{ static int vs = -1; int v = radio_vox_on() + (rv.vox ? 2 : 0); if (v != vs) { vs = v; if (screen != S_ABOUT && !active_toast.remaining_ms) status_bar(); } }	// 1.5: VOX in the top bar
#endif
	{	// texts: always while Text is up; on an FM channel or VFO also in the background when Settings > Text alerts is on
		int text_app = screen == S_APP && app_id == A_TEXT;
		int bg = ui_setting(SET_TEXTBG)->v && rv.mode == 0 && !rv.am && !rv.scan && !rv.dual && screen != S_APP;
		if (!text_app) radio_text_listen(bg ? 2 : 0);
	}
}

void ui_tick_location(uint32_t ms)
{
	{ static uint32_t rg; if ((rg += ms) >= 1000) { rg = 0; region_update(); } }	// the band plan follows the position
	if (screen == S_APP && app_id == A_SAT) sat_work();	// pass search, bit by bit (sat_ui.inc)
	if (gps.fix) {
		int32_t dla = gps.lat_e5 - saved.last_lat, dlo = gps.lon_e5 - saved.last_lon;
		if (saved.last_lat == 0x7FFFFFFF || dla > 2000 || dla < -2000 || dlo > 3000 || dlo < -3000) {
			saved.last_lat = gps.lat_e5; saved.last_lon = gps.lon_e5; settings_dirty();
		}
	}
}

void ui_tick_tx_display(uint32_t ms)
{
	if (burst_ms) { burst_ms = burst_ms > ms ? burst_ms - ms : 0; if (!burst_ms) radio_burst(0); }
	if (rv.tx && screen == S_HOME && !active_toast.remaining_ms) {	// the TX seconds counter
		static uint32_t txd; txd += ms;
		if (txd >= 1000) { txd = 0; home_info(); }
	}
}

void ui_tick_toast(uint32_t ms)
{
	if (!toast_expired(&active_toast, ms)) return;
	if (screen == S_APP && app_id == A_FM) fm_redraw();
	else if (screen == S_PIN) pin_part();
	else if (screen == S_APP) {
		if (active_list.hint_y >= 274 && active_list.hint_y < SAFE_H) {	// a list: its line of keys is painted whole again, so not cleared first
			int hb = active_list.hint_y + f_tiny.h + (active_list.hint_two_lines ? 15 : 0);	// (1.7: a hint can take two lines)
			gfx_fill(0, 274, SAFE_W, active_list.hint_y - 274, C_BG);
			if (hb < SAFE_H) gfx_fill(0, hb, SAFE_W, SAFE_H - hb, C_BG);
		} else gfx_fill(0, 274, SAFE_W, SAFE_H - 274, C_BG);
		redraw_soft = 1; app_draw(); redraw_soft = 0;
	}
	else ui_redraw();
}

void ui_tick_status(uint32_t ms)
{
	static uint8_t last_minute = 255, last_hour = 255, last_batt = 255;
	if (clock_update_time(ms)) last_minute = 255;
	if (rv.minute != last_minute || rv.hour != last_hour || rv.battery != last_batt) {	// 1.5: the hour too (a new time zone)
		last_minute = rv.minute; last_hour = rv.hour; last_batt = rv.battery;
		if (screen != S_ABOUT && !active_toast.remaining_ms) status_bar();
		if (screen == S_HOME && !active_toast.remaining_ms) home_gps();
	}
}

typedef struct {
	char name[17];
	uint32_t hz, src, tg, dmr_call_seq;
	uint8_t scan, dual, tx, mode, level, rx;
	int roaming;
} ui_receiver_display_t;

static void receiver_display_update(ui_receiver_display_t *seen)
{
	if (radio_changed()) {
		if (screen == S_HOME && !home_entry.frequency[0] && !home_entry.channel[0]) {
			if (rv.level != seen->level || rv.rx != seen->rx) { home_meter(); home_info(); home_name(); }
			{ int rk = radio_roam_kept();	// (EA7JRS: roaming keeps the TG: the label changes)
			  if (rv.mode == 1 && (rv.src != seen->src || rv.tg != seen->tg || rv.rx != seen->rx || dmr_call.seq != seen->dmr_call_seq || rk != seen->roaming)) { seen->dmr_call_seq = dmr_call.seq; seen->roaming = rk; home_side_b(); } }
			if (strcmp(rv.name, seen->name) || rv.hz != seen->hz || rv.scan != seen->scan || rv.dual != seen->dual || rv.mode != seen->mode) {
				home_live(); if (rv.dual != seen->dual || rv.mode != seen->mode) home_side_b();	// 1.4: and the lower card when the mode changes (the air band: AM)
			}
		}
		if (screen == S_APP && app_id == A_SCAN) scan_draw_part(0);
		if (rv.tx != seen->tx) {		// a transmission ended by itself (TX limit)
			if (!rv.tx && screen == S_HOME) { home_live(); if (radio_tx_why()[0]) toast(radio_tx_why()); }
			seen->tx = rv.tx;
		}
		seen->level = rv.level; seen->rx = rv.rx; seen->src = rv.src; seen->tg = rv.tg; strcpy(seen->name, rv.name); seen->hz = rv.hz;
		seen->scan = rv.scan; seen->dual = rv.dual; seen->mode = rv.mode;
	}
}

void ui_tick_live(uint32_t ms)
{
	// the radio: the home card follows the receiver; the live apps follow their data
	static uint32_t live_acc;
	static ui_receiver_display_t seen = { .level = 255, .rx = 255 };
	live_acc += ms;
	// 1.3: the meter and its line follow the signal while a message is up too (a message is on the bottom card): a newly
	// typed frequency showed the last one's signal until its message had gone
	{ static uint8_t t_lv, t_rx, t_bl;
	  if (active_toast.remaining_ms && screen == S_HOME && !home_entry.frequency[0] && !home_entry.channel[0] && (rv.level != t_lv || rv.rx != t_rx || rv.blocked != t_bl)) { home_meter(); home_info(); home_name(); }
	  t_lv = rv.level; t_rx = rv.rx; t_bl = rv.blocked; }
	if (live_acc >= 100 && !active_toast.remaining_ms) {
		live_acc = 0;
		home_update_mic(screen == S_HOME && !home_entry.frequency[0] && !home_entry.channel[0]);
		receiver_display_update(&seen);
		aprs_ui_tick(idle_key_ms);
		{	// a page came in (POCSAG or FLEX): light the screen (main.c) and, one tick later, the chime
			static uint32_t seen; int v = ui_setting(SET_PAGEALERT)->v;
			if (page_snd && !page_wake) { page_snd = 0; chime(); }
			if (pager_seq != seen) { seen = pager_seq; if (v != 2) { page_wake = 1; page_snd = v == 0; } }
		}
		if (pager_refresh()) led_unread |= 4;
		if (sstv_new() && screen == S_APP && app_id == A_SSTV) sstv_status();
		if (ui_is_app(A_SCOPE)) scope_app_refresh();
		if (ui_is_app(A_HUNT)) hunt_refresh();
	}
}

static void text_alerts_tick(void)
{
	{	// a text came in with Text not open: a banner, as the UV-32 shows it
		static int seen_n = -1;
		if (seen_n < 0) seen_n = wxt.n;
		if (wxt.n < seen_n) seen_n = wxt.n;
		if (wxt.n > seen_n) {
			const wx_msg_t *m = &wxt.log[wxt.n - 1];
			if (m->st == WX_GOT && !(screen == S_APP && app_id == A_TEXT)) {
				text_banner(m->t, (uint32_t)m->from, 0); led_unread |= 2;
			}
			seen_n = wxt.n;
		}
	}
	{	// 1.6 (GitHub bug 41, OE1PNN): a DMR text with Text not open: the banner too (it came for WaveX's own texts only,
		// so a received DMR text went unnoticed), the screen lit, and "TXT n" on the top bar until the Text app is opened
		static uint32_t dseq; static int dfirst = 1;
		if (dfirst) { dfirst = 0; dseq = dmr_msg_seq; }
		if (dmr_msg_seq != dseq) {
			dseq = dmr_msg_seq;
			const dmr_msg_t *m = dmr_nmsg ? &dmr_msgs[dmr_nmsg - 1] : 0;
			if (m && !m->mine && !(screen == S_APP && (app_id == A_TEXT || app_id == A_CHATS))) {
				if (unread_txt < 99) unread_txt++;
				led_unread |= 2;
				// 1.8 test6 (Discord, rdias85): scanning DMR channels, other people's texts beeped every minute. While scanning
				// only a text to this radio's own ID lights the screen and sounds; the others just wait in Messages
				int quiet = radio_scanning() && (m->group || !radio_dmr_id_now() || m->dst != radio_dmr_id_now());
				if (!quiet) page_wake = 1;
				if (screen == S_HOME) status_bar();	// (first: the banner goes over its top)
				if (!quiet && screen != S_PIN && screen != S_PC) text_banner(m->text, m->src, 1);
			}
		}
	}
}

static void missed_call_tick(void)
{
	// 1.6 (GitHub bug 42, OE1PNN): a DMR private call to this radio's ID lights the screen. Not answered (nothing sent
	// within 20 s of its end): "Missed call" with the caller, a chime, "CALL n" on the top bar until Recent calls or the
	// Call app is opened, and the caller in the Call app's recents (OK there calls back)
	static uint32_t pc_src, pc_ms; static uint8_t pc_on, pc_wait;
	uint32_t me = radio_dmr_id_now();	// 1.8: the channel's own ID counts for missed calls
	int priv = rv.rx && rv.mode == 1 && !rv.group && rv.src && me && rv.tg == me;
	if (priv && !pc_on) { pc_on = 1; pc_wait = 0; pc_src = rv.src; page_wake = 1; }
	else if (pc_on && !rv.rx) { pc_on = 0; pc_wait = 1; pc_ms = 0; }
	if (pc_wait) {
		if (rv.tx) pc_wait = 0;			// answered
		else if ((pc_ms += 1000) >= 20000) {
			pc_wait = 0;
			if (missed_calls < 99) missed_calls++;
			led_unread |= 8; page_wake = 1;
			call_log_missed(pc_src);
			if (screen == S_HOME) status_bar();	// (first: the banner goes over its top)
			if (screen != S_PIN && screen != S_PC) {
				char w[80], *q = put_s(w, "From "); q = put_caller(q, pc_src, 0); q = put_s(q, "   "); time_text(q);
				gfx_round(2, 2, SAFE_W - 4, 60, 16, C_GROUP, C_BG);
				gfx_round(12, 10, 26, 26, 7, C_ORANGE, C_GROUP);
				gfx_icon(15, 13, icons_small[IC_PHONE], ICON_SMALL, C_WHITE, C_ORANGE);
				gfx_text(&f_tiny, 46, 15, "MISSED PRIVATE CALL", C_DIM, C_GROUP);
				text_fit(&f_small, 14, 38, w, C_TEXT, C_GROUP, SAFE_W - 14);
				active_toast.remaining_ms = 5000;
			}
			chime();
		}
	}
}

static void message_and_monitor_refresh(void)
{
	if (screen == S_APP && app_id == A_RADIOCHK) radiochk_draw(0);
	if (screen == S_APP && app_id == A_SAT) sats_refresh(&active_list);
	p25_track();
	if (screen == S_APP && app_id == A_P25) p25_draw(0);
	text_and_chats_refresh();
	signals_refresh();
}

static void gps_clock_refresh(void)
{
	static uint8_t last_fix = 255;
	if (screen == S_APP && app_id == A_GPS) gps_draw_part(0);
	clock_second_refresh();
	if (gps.fix != last_fix) { last_fix = gps.fix; if (screen == S_HOME && !active_toast.remaining_ms) { home_gps(); status_bar(); } }
	else if (screen == S_HOME && !active_toast.remaining_ms) home_gps();
}

void ui_tick_second(uint32_t ms)
{
	static uint32_t redraw_acc;
	redraw_acc += ms;
	if (redraw_acc < 1000) return;
	text_alerts_tick();
	missed_call_tick();
	message_and_monitor_refresh();
	home_digital_refresh(screen == S_HOME && !home_entry.frequency[0] && !home_entry.channel[0] && !active_toast.remaining_ms);
	fm_status_refresh();
	redraw_acc = 0;
	gps_clock_refresh();
}
