// SPDX-License-Identifier: GPL-3.0-or-later
// ---- WaveX DM-32 1.1: key actions and long presses, the channel editor, Find, your zones on the radio, the
// weather alert screen, the sleep timer, the satellite pass alarm, Tools > GPS track, Freq counter and VOR ident.
// Included by ui.c just before the key handling.

static int light_home; static void home_live(void); static void ched_draw(void);

// Quick settings (remko janse, PR #153): a short Settings page for the field, by a key action (SK2 held on a new radio):
// what the channel in use has of its own first (1.7: DMR talk group, timeslot and colour code; the talk group of a P25,
// NXDN or dPMR channel; an FM channel with a split: the repeater), then "More settings" (GPS, cable, power, width,
// backlight, auto off, brightness); with nothing of the channel's, that page at once. Back: the home screen
static void quick_open(void)
{
	if (set_grp != QGRP && set_grp != QGRP2) { quick_g = set_grp; quick_i = set_i; quick_t = set_top; }
	int v = radio_is_vfo(), d = radio_digital(); quick_n = 0;
	if (rv.mode == 1) { quick_rows[quick_n++] = v ? SET_TG : QV_TG; quick_rows[quick_n++] = v ? SET_TS : QV_TS; quick_rows[quick_n++] = v ? SET_CC : QV_CC; }
	else if (!v && chm_has_tg(d)) quick_rows[quick_n++] = QV_TG;
	else if (rv.mode == 0 && (radio_repeater_mode_get() || radio_tx_hz() != rv.hz)) quick_rows[quick_n++] = QV_RPT;
	if (quick_n) quick_rows[quick_n++] = QV_MORE;
	screen = S_SETTINGS; set_grp = quick_n ? QGRP : QGRP2; set_par = -1; set_i = set_top = 0; settings_draw();
}

// ---- key actions (Settings > Keys): what SK1, and SK1 / SK2 / P1 / P2 held, do ----
static void key_action(int a)
{
	switch (a) {
	case 1: fm_button(); return;
	case 2: light_home = screen == S_HOME; open_app(A_LIGHT); return;
	case 3: radio_monitor(!radio_monitoring()); toast(radio_monitoring() ? "Monitor on" : "Monitor off"); if (screen == S_HOME) home_pills(); return;
	case 4: if (screen != S_HOME) { leave_active_app(); screen = S_HOME; home_draw(); } radio_scan(!radio_scanning()); home_live(); return;
	case 5: open_app(A_CALL); return;
	case 6: open_app(A_SMETER); return;
	case 7: { int was = radio_is_vfo() ? 0 : vfo_clean(); radio_toggle_vfo(); if (screen == S_HOME) home_draw(); vfo_clean_note(was); return; }	// (1.3: the VFO comes up clean)
	case 8: { int z = radio_zone(), zc = zone_count();
		for (int k = 0; k < zc; k++) { z = (z + 1) % zc; if (zone_len(z)) break; }
		radio_select(z, 0); { char t[80], *p = put_s(t, "Zone "); strncpy(p, zone_name(z), 16); p[16] = 0; toast(t); }
		if (screen == S_HOME) home_draw();
		return; }
	case 9: settings[SET_POWER].v = (uint8_t)((settings[SET_POWER].v + 1) % 3); settings_apply(SET_POWER);
		{ char t[80], *p = put_s(t, "TX power "); put_s(p, v_pow[settings[SET_POWER].v]); toast(t); } return;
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
	if (ls >= 0 && settings[ls].v) { pend_key = k; pend_fired = 0; pend_ms = 0; return 1; }
	// 1.3: SK1 held with no hold job set. On the VFO: straight back to the channels, from any mode. On a channel, with
	// another zone in channel mode to go to: that zone (zone to zone without stepping through every channel). The
	// press then acts when the key is let go; with nothing to hold for it acts at once, as before
	if (k == K_SK1 && ls >= 0 && screen == S_HOME && (radio_is_vfo() || radio_zone_ch_other()) && !settings[SET_SK1K].v && !entry[0] && !chn_entry[0]) { pend_key = k; pend_fired = 0; pend_ms = 0; return 1; }
	if (k == K_SK1 && settings[SET_SK1K].v && screen == S_HOME) { key_action(settings[SET_SK1K].v); return 1; }
	return 0;
}
static void keys11_tick(uint32_t ms)
{
	if (!pend_key) return;
	if (raw_key == pend_key) {
		pend_ms += ms;
		if (pend_ms >= 700 && !pend_fired) {
			int ls = long_setting(pend_key); pend_fired = 1;
			if (ls >= 0 && settings[ls].v) key_action(settings[ls].v);
			else if (pend_key == K_SK1 && screen == S_HOME && radio_is_vfo()) { if (rv.scan) radio_scan(0); to_channels(); home_draw(); if (!radio_is_vfo()) ch_note(); }	// 1.3
			else if (pend_key == K_SK1 && screen == S_HOME && radio_zone_ch_jump()) { home_draw(); ch_note(); }
		}
		return;
	}
	int k = pend_key; pend_key = 0;
	if (pend_fired) return;
	// 1.1.2: a quick SK1 press does the "SK1 key" action when one is set, also with an "SK1 hold" action (it fell back
	// to the default job then, whatever SK1 key said)
	if (k == K_SK1 && settings[SET_SK1K].v && screen == S_HOME) { key_action(settings[SET_SK1K].v); return; }
	k11_bypass = 1; ui_key2(k); k11_bypass = 0;	// let go quickly: the key's normal job
}

// ---- multi-tap letters (names, Find) ----
static int mt_tap = -1, mt_i; static uint32_t mt_ms;
static void multitap(char *s, int max, int k)
{
	static const char *const nt[10] = { " 0", "-/1", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9" };
	int n = (int)strlen(s), d = k - K_0, m = (int)strlen(nt[d]);
	if (d == mt_tap && mt_ms < 1000 && n) { mt_i = (mt_i + 1) % m; s[n - 1] = nt[d][mt_i]; }
	else if (n < max) { mt_i = 0; s[n] = nt[d][0]; s[n + 1] = 0; }
	mt_tap = d; mt_ms = 0;
}

#include "chedit.inc"	// the channel editor (1.7: its own file, the rows of each mode)

// ---- your zones in the channel list: # edit, * delete (twice), 2 / 8 move, 5 add here, 7 priority, 1 find, 3 / 9 page ----
static uint32_t del_ms = 999999; static int del_i = -1;
static int channels_key11(int k)	// 1: handled
{
	int mine = zone_is_mine(ch_zone);
	if (k == K_1) { open_app(A_FIND); return 1; }
	if ((k == K_3 || k == K_9) && lst_n) {	// a page up / down
		int step = k == K_9 ? LROWS : -LROWS;
		lst_i = lst_i + step < 0 ? 0 : lst_i + step >= lst_n ? lst_n - 1 : lst_i + step;
		lst_top = lst_i < lst_top ? lst_i : lst_i >= lst_top + LROWS ? lst_i - LROWS + 1 : lst_top;
		channels_draw(); return 1;
	}
	if (k == K_7 && lst_n) {
		int pz, pi; if (radio_prio(&pz, &pi) && pz == ch_zone && pi == lst_i) { radio_set_prio(-1, 0); toast("Priority channel off"); }
		else { radio_set_prio(ch_zone, lst_i); toast(settings[SET_PRIOW].v ? "Priority channel set" : "Priority set: turn on Settings >\nScan & more > Priority ch."); }
		return 1;
	}
	if (k == K_4 && lst_n) {		// 1.3: left out of scans for good, or back in
		int on = !radio_chan_skip(ch_zone, lst_i);
		if (radio_chan_skip_set(ch_zone, lst_i, on)) { list_row(lst_i); toast(on ? "Left out of scans" : "Back in the scans"); }
		else toast("Yours, Memories and WaveX's channels only");
		return 1;
	}
	if (!mine) return 0;
	if (k == K_HASH && lst_n) { ched_open(ch_zone, lst_i, zone_chan(ch_zone, lst_i)); return 1; }
	if (k == K_5) {				// a new channel after this one: what the radio is on now
		chan_t c; memset(&c, 0, sizeof c);
		if (radio_is_vfo()) {
			static const uint8_t rec[9] = { 0, 1, 3, 2, 4, 5, 6, 7, 8 };	// the card's modes (FM DMR P25 NXDN NXDN96 dPMR YSF M17 D-STAR) as the record's
			c.rx = rv.hz; c.tx = radio_tx_hz(); c.rx_tone = radio_tone(); c.tx_tone = radio_tx_tone(); c.wide = (uint8_t)radio_wide();
			c.digital = rv.mode <= 8 ? rec[rv.mode] : 0;	// 1.4: the VFO's mode (only DMR was kept: a P25 or NXDN frequency became an FM channel)
			if (!c.digital && (rv.mode == 9 || rv.am)) c.am = rv.mode == 9 ? 2 : 1;	// SSB / AM (the air band): receive only
			strcpy(c.name, "New");
		}
		else c = *zone_chan(radio_zone(), radio_index());
		c.cc = c.cc ? c.cc : 1; c.ts = c.ts ? c.ts : 1;
		ed_back_app = lst_n ? lst_i + 1 : 0;
		ched_open(ch_zone, -1, &c); return 1;
	}
	if (k == K_STAR && lst_n) {
		if (del_i == lst_i && del_ms < 2000) {
			del_i = -1;
			int ok = chans_remove(zone_mine_index(ch_zone), lst_i);
			int keep = lst_i; channels_open(ch_zone); lst_i = keep < lst_n ? keep : lst_n - 1; if (lst_i < 0) lst_i = 0; lst_top = lst_i >= LROWS ? lst_i - LROWS + 1 : 0;
			channels_draw(); toast(ok ? "Deleted" : "Not deleted"); return 1;
		}
		del_i = lst_i; del_ms = 0; toast("Press * again to delete"); return 1;
	}
	if ((k == K_2 || k == K_8) && lst_n > 1) {
		int to = lst_i + (k == K_8 ? 1 : -1);
		if (to < 0 || to >= lst_n) return 1;
		if (chans_move(zone_mine_index(ch_zone), lst_i, to)) { lst_i = to; lst_top = lst_i < lst_top ? lst_i : lst_i >= lst_top + LROWS ? lst_i - LROWS + 1 : lst_top; channels_draw(); }
		else toast("Not moved");
		return 1;
	}
	return 0;
}
static int zones_key11(int k)
{
	if (k != K_HASH) return 0;
	char nm[80] = "My channels"; int n = chans_zones();
	if (n) { char *p = put_s(nm, "Zone "); put_u(p, (uint32_t)n + 1, 1, ' '); }
	int z = radio_new_zone(nm);	// 1.2: the zone in use keeps its place (radio_channels_reload took it back to WaveX)
	if (z < 0) { toast("No room for another zone"); return 1; }
	channels_open(3 + z); app_id = A_CHANNELS; channels_draw();
	toast("New zone: 5 adds a channel"); return 1;
}

// ---- Find: type part of a name (letters on 2-9); every zone is searched ----
#define NFOUND 40
static char fd_q[13]; static int fd_n; static uint8_t fd_z[NFOUND]; static uint16_t fd_i[NFOUND]; static int fd_dirty;
static int has_text(const char *s, const char *q)
{
	for (; *s; s++) {
		int i = 0;
		while (q[i] && s[i]) { char a = s[i], b = q[i]; if (a >= 'a' && a <= 'z') a = (char)(a - 32); if (a != b) break; i++; }
		if (!q[i]) return 1;
	}
	return 0;
}
static void find_run(void)
{
	fd_n = 0;
	if (!fd_q[0]) return;
	for (int z = 0; z < zone_count() && fd_n < NFOUND; z++)
		for (int i = 0, n = zone_len(z); i < n && fd_n < NFOUND; i++)
			if (has_text(zone_chan(z, i)->name, fd_q)) { fd_z[fd_n] = (uint8_t)z; fd_i[fd_n] = (uint16_t)i; fd_n++; }
}
static void find_row(int i, char *a, char *b)
{
	const chan_t *c = zone_chan(fd_z[i], fd_i[i]);
	strncpy(a, c->name, 12); a[12] = 0;
	put_freq(b, c->rx, 3);
}
static void find_draw(void)
{
	app_title("Find");
	gfx_round(CARD_X, LIST_Y - 6, CARD_W, 30, 10, C_CARD, C_BG);
	gfx_fill(16, LIST_Y, 190, 18, C_CARD);
	gfx_text(&f_small, 16, LIST_Y, fd_q[0] ? fd_q : "Type a name: keys 2-9", fd_q[0] ? C_TEXT : C_DIM, C_CARD);	// 1.7: it ran out of its box
	gfx_fill(0, LIST_Y + 30, SAFE_W, LROWS * LROW_H - 30 + 30, C_BG);
	int save_top = lst_top;
	// the results under the search box: four rows
	int rows = fd_n - lst_top < 4 ? fd_n - lst_top : 4;
	for (int r = 0; r < rows; r++) {
		int i = lst_top + r, y = LIST_Y + 32 + r * 40, sel = i == lst_i;
		char a[64] = "", b[64] = "";
		find_row(i, a, b);
		fit_dots(&f_small, a, 204 - gfx_text_w(&f_small, b) - 8 - 16);	// 1.7: a long name stops short of the frequency
		gfx_round(6, y, 208, 38, 10, sel ? C_SELBG : C_CARD, C_BG);
		gfx_text(&f_small, 16, y + 10, a, sel ? C_SELTX : C_TEXT, sel ? C_SELBG : C_CARD);
		gfx_text_r(&f_small, 204, y + 10, b, sel ? C_SELTX : C_DIM, sel ? C_SELBG : C_CARD);
	}
	if (fd_q[0] && !fd_n) gfx_text_c(&f_small, SAFE_W / 2, LIST_Y + 60, "Nothing found", C_DIM, C_BG);
	lst_top = save_top;
	gfx_text_c(&f_tiny, SAFE_W / 2, 276, "OK: listen   Up Dn: pick   Back: delete", C_DIM, C_BG);
}
static void find_open(void) { fd_q[0] = 0; fd_n = 0; lst_i = lst_top = 0; lst_n = 0; mt_tap = -1; }
static void find_key(int k)
{
	if (k >= K_0 && k <= K_9) { multitap(fd_q, 12, k); fd_dirty = 1; find_run(); lst_i = lst_top = 0; find_draw(); return; }
	if (k == K_OK && fd_n) { radio_select(fd_z[lst_i], fd_i[lst_i]); screen = S_HOME; home_draw(); return; }
	if ((k == K_UP || k == K_DOWN) && fd_n) {
		lst_i = (lst_i + (k == K_DOWN ? 1 : fd_n - 1)) % fd_n;
		if (lst_i < lst_top) lst_top = lst_i;
		if (lst_i >= lst_top + 4) lst_top = lst_i - 3;
		find_draw();
	}
}
static int find_back(void) { int n = (int)strlen(fd_q); if (!n) return 0; fd_q[n - 1] = 0; mt_tap = -1; find_run(); lst_i = lst_top = 0; find_draw(); return 1; }

// ---- the weather alert: a full screen, a chime every 3 s, any key ends it ----
static uint32_t wxa_chime;
static void wxalert_draw(void)
{
	const same_msg_t *m = wx_alert_msg();	// what its SAME header said (weather.inc), when one came
	if (m) {
		color_t c = wx_level_col(same_event_level(m->ev)); if (c == C_DIM) c = C_ORANGE;
		gfx_clear(C_BG);
		gfx_round(CARD_X, 40, CARD_W, 222, 18, c, C_BG);
		gfx_icon(SAFE_W / 2 - 15, 50, icons[IC_WEATHER], ICON_SIZE, C_WHITE, c);
		wx_alert_body(m, wx_hist_mine[0], 92, C_WHITE, c);
		char t[48], *p = put_s(t, "NOAA "); p = put_freq(p, radio_wx_alert_hz(), 3);
		gfx_text_c(&f_tiny, SAFE_W / 2, 242, t, C_WHITE, c);
		gfx_text_c(&f_tiny, SAFE_W / 2, 270, "Listening now. Any key: back", C_DIM, C_BG);
		return;
	}
	gfx_clear(C_BG);
	gfx_round(CARD_X, 40, CARD_W, 210, 18, C_ORANGE, C_BG);
	gfx_icon(SAFE_W / 2 - 15, 56, icons[IC_WEATHER], ICON_SIZE, C_WHITE, C_ORANGE);
	gfx_text_c(&f_big, SAFE_W / 2, 100, "WEATHER", C_WHITE, C_ORANGE);
	gfx_text_c(&f_big, SAFE_W / 2, 134, "ALERT", C_WHITE, C_ORANGE);
	char t[80], *p = put_s(t, "NOAA "); p = put_freq(p, radio_wx_alert_hz(), 3);
	gfx_text_c(&f_small, SAFE_W / 2, 178, t, C_WHITE, C_ORANGE);
	gfx_text_c(&f_small, SAFE_W / 2, 204, "1050 Hz alert tone heard", C_WHITE, C_ORANGE);
	gfx_text_c(&f_tiny, SAFE_W / 2, 270, "Listening now. Any key: back", C_DIM, C_BG);
}
static void wxalert_tick(uint32_t ms)
{
	static int was;
	int on = radio_wx_alert();
	if (on && !was) { backlight(1); screen = S_APP; app_id = A_WXALERT; wxalert_draw(); wxa_chime = 3000; }
	was = on;
	if (on && (wxa_chime += ms) >= 3000) { wxa_chime = 0; beep_tone(1050, 300); beep_tone(0, 100); beep_tone(1050, 300); beep_done(); }
}

// ---- the sleep timer: the radio turns itself off after the time set (main.c asks ui_sleep_due) ----
static uint32_t sleep_ms, sleep_left_ms;
static void sleep11_set(int v) { static const uint32_t m[] = { 0, 15, 30, 60, 120 }; sleep_left_ms = m[v % 5] * 60000u; sleep_ms = 0; if (v && !restoring) toast("Sleep timer on"); }
static void sleep11_tick(uint32_t ms)
{
	if (!sleep_left_ms) return;
	uint32_t was = sleep_left_ms;
	sleep_left_ms = sleep_left_ms > ms ? sleep_left_ms - ms : 1;
	if (was > 60000 && sleep_left_ms <= 60000) toast("Sleep: off in 1 minute");
}
int ui_sleep_due(void) { return sleep_left_ms == 1; }

// ---- the satellite pass alarm: a chime and a note this long before a pass begins ----
static double pa_said[MAXSATS];
static void pass_alarm_tick(uint32_t ms)
{
	static uint32_t t;
	if (!settings[SET_SATALARM].v || !gps.have_time || !have_pos() || (t += ms) < 200) return;
	t = 0;
	if (!(screen == S_APP && app_id == A_SAT)) sats_step(jd_now(), obs_lat(), obs_lon(), 1);
	double now = jd_now(), lead = (settings[SET_SATALARM].v == 1 ? 5.0 : 10.0) / 1440.0;
	for (int i = 0; i < NSATS; i++) {
		double r = passes[i].rise_jd;
		if (r > now && r - now <= lead && pa_said[i] != r && passes[i].max_el >= 10.0) {
			pa_said[i] = r;
			char t2[80], *p = put_s(t2, satdefs[i].name); p = put_s(p, " pass in "); put_u(p, (uint32_t)((r - now) * 1440.0 + 0.5), 1, ' '); p = t2 + strlen(t2); put_s(p, " min");
			backlight(1); toast(t2); beep_tone(880, 120); beep_tone(0, 60); beep_tone(1175, 160); beep_done();
		}
	}
}

// ---- Tools > GPS track ----
static uint32_t tr_clear_ms = 999999;
static void trackapp_draw(void)
{
	char t[80], *p;
	app_title("GPS track");
	gfx_round(CARD_X, 56, CARD_W, 150, 14, C_CARD, C_BG);
	uint32_t ev = track_every();
	p = put_s(t, ev ? "Logging every " : "Not logging");
	if (ev) { if (ev >= 60) { p = put_u(p, ev / 60, 1, ' '); put_s(p, " min"); } else { p = put_u(p, ev, 1, ' '); put_s(p, " s"); } }
	gfx_text(&f_small, 16, 66, t, ev ? C_GREEN : C_DIM, C_CARD);
	p = put_u(t, track_points(), 1, ' '); put_s(p, " points saved");
	gfx_text(&f_med, 16, 96, t, C_TEXT, C_CARD);
	gfx_text(&f_small, 16, 130, gps.fix ? "GPS: fix" : "GPS: no fix yet", gps.fix ? C_GREEN : C_ORANGE, C_CARD);
	gfx_text(&f_tiny, 16, 160, "GPX file: on the cable, at", C_DIM, C_CARD);
	gfx_text(&f_tiny, 16, 178, "wavexradio.com/dm32 > Track", C_DIM, C_CARD);
	gfx_text_c(&f_tiny, SAFE_W / 2, 262, "OK: start / stop   * twice: clear", C_DIM, C_BG);
	gfx_text_c(&f_tiny, SAFE_W / 2, 278, "Settings > Scan & more: how often", C_DIM, C_BG);
}
static void trackapp_key(int k)
{
	if (k == K_OK) { settings[SET_TRACK].v = track_every() ? 0 : (settings[SET_TRACK].v ? settings[SET_TRACK].v : 2); if (!track_every() && !settings[SET_TRACK].v) settings[SET_TRACK].v = 2; settings_apply(SET_TRACK); trackapp_draw(); return; }
	if (k == K_STAR) { if (tr_clear_ms < 2000) { track_clear(); toast("Track cleared"); trackapp_draw(); tr_clear_ms = 999999; } else { tr_clear_ms = 0; toast("Press * again to clear"); } }
}

// ---- Tools > Freq counter (experimental): the receiver chip's own counter finds a strong nearby transmitter ----
static uint32_t fc_last, fc_same;
static void fcount_draw(int full)
{
	char t[80], *p;
	if (full) { app_title("Freq counter"); gfx_text_c(&f_tiny, SAFE_W / 2, 262, "Key up a radio close to this one", C_DIM, C_BG); gfx_text_c(&f_tiny, SAFE_W / 2, 278, "Experimental: OK tunes to it", C_DIM, C_BG); }
	if (full) gfx_round(CARD_X, 70, CARD_W, 120, 14, C_CARD, C_BG);	// 1.5: the card once, the figures in panels (issue #74)
	uint32_t raw0d = 0, raw0e = 0; int v = rf_counter_read(&raw0d, &raw0e);
	if (v > 0 && (uint32_t)v == fc_last) fc_same++; else fc_same = 0;
	if (v > 0) fc_last = (uint32_t)v;
	if (fc_last) { p = put_freq(t, fc_last * 10u, 4); put_s(p, " MHz"); } else put_s(t, "Listening...");
	gfx_text_box(&f_big, CARD_X + 6, 96, CARD_W - 12, 40, (CARD_W - 12 - gfx_text_w(&f_big, t)) / 2, 4, t, fc_same >= 2 ? C_GREEN : C_DIM, C_CARD);
	p = put_s(t, "0D "); for (int i = 12; i >= 0; i -= 4) *p++ = "0123456789ABCDEF"[(raw0d >> i) & 15];
	p = put_s(p, "  0E "); for (int i = 12; i >= 0; i -= 4) *p++ = "0123456789ABCDEF"[(raw0e >> i) & 15]; *p = 0;
	gfx_text_box(&f_tiny, CARD_X + 6, 156, CARD_W - 12, 20, (CARD_W - 12 - gfx_text_w(&f_tiny, t)) / 2, 4, t, C_DIM, C_CARD);
}

#include "vor.inc"	// Tools > VOR

// ---- 1.1: typing a custom repeater offset (kHz, # for + / -) or a custom DMR talk group, from Settings ----
// (1.3: the UTC offset; 1.5.1 (GitHub #111): kind 4, the APRS frequency, six digits, 144630 = 144.630 MHz)
static int ne_kind; static uint32_t ne_val; static int ne_neg;
static int ne_nd, ne_fresh;		// kind 4: the digits typed so far; the one shown is replaced by the first digit
// 1.5 (GitHub #75): the UTC offset also steps with Up / Down through the offsets in use (whole hours, :30 and :45), and
// the local time it gives shows as it changes
static const int16_t utc_offs[] = { -720, -660, -600, -570, -540, -480, -420, -360, -300, -240, -210, -180, -120, -60, 0, 60, 120, 180,
	210, 240, 270, 300, 330, 345, 360, 390, 420, 480, 525, 540, 570, 600, 630, 660, 720, 765, 780, 840 };
static int ne_minutes(void) { return (int)(ne_val / 100 * 60 + (ne_val % 100 > 59 ? 59 : ne_val % 100)) * (ne_neg ? -1 : 1); }
static void ne_set_minutes(int m) { ne_neg = m < 0; if (m < 0) m = -m; ne_val = (uint32_t)(m / 60 * 100 + m % 60); }
static void nument_draw(void)
{
	char t[32], *p;
	app_title(ne_kind == 1 ? "Custom offset" : ne_kind == 3 ? "UTC offset" : ne_kind == 4 ? "APRS frequency" : "Talk group");
	gfx_round(CARD_X, 70, CARD_W, 110, 14, C_CARD, C_BG);
	p = t;
	if (ne_kind == 1) { *p++ = ne_neg ? '-' : '+'; p = put_u(p, ne_val / 1000, 1, ' '); *p++ = '.'; p = put_u(p, ne_val % 1000, 3, '0'); put_s(p, " MHz"); }
	else if (ne_kind == 3) { p = put_s(p, "UTC"); *p++ = ne_neg ? '-' : '+'; p = put_u(p, ne_val / 100, 1, ' '); *p++ = ':'; put_u(p, ne_val % 100, 2, '0'); }	// hours:minutes
	else if (ne_kind == 4) {		// "144.6__ MHz": the digits so far, the rest to come
		char d[7]; uint32_t v = ne_val; for (int k = ne_nd - 1; k >= 0; k--) { d[k] = (char)('0' + v % 10); v /= 10; }
		for (int k = 0; k < 6; k++) { if (k == 3) *p++ = '.'; *p++ = k < ne_nd ? d[k] : '_'; }
		put_s(p, " MHz");
	}
	else { if (ne_val) put_u(p, ne_val, 1, ' '); else put_s(p, "_"); }
	gfx_text_c(&f_big, SAFE_W / 2, ne_kind == 3 ? 82 : 104, t, C_TEXT, C_CARD);
	if (ne_kind == 3) {
		if (gps.tod_ok) {		// the local time with this offset (no summer time: the offset is the whole of it)
			int lm = ((gps.hour * 60 + gps.minute + ne_minutes()) % 1440 + 1440) % 1440, h = lm / 60;
			p = put_s(t, "Local time "); if (!settings[SET_HOURS].v) h = h % 12 ? h % 12 : 12;
			p = put_u(p, (uint32_t)h, 1, ' '); *p++ = ':'; p = put_u(p, (uint32_t)(lm % 60), 2, '0');
			p = put_s(p, "   UTC "); p = put_u(p, gps.hour, 2, '0'); *p++ = ':'; put_u(p, gps.minute, 2, '0');
			gfx_text_c(&f_small, SAFE_W / 2, 126, t, C_TEXT, C_CARD);
		} else gfx_text_c(&f_small, SAFE_W / 2, 126, "No time yet (GPS)", C_DIM, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 152, "Up Dn: change   or type 545 = 5:45", C_DIM, C_CARD);
	}
	else if (ne_kind == 4) {
		gfx_text_c(&f_tiny, SAFE_W / 2, 136, "Type 144630 for 144.630 MHz", C_DIM, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 154, "144.000 to 148.000 MHz", C_DIM, C_CARD);
	}
	else gfx_text_c(&f_tiny, SAFE_W / 2, 150, ne_kind == 1 ? "Type kHz: 7600 = 7.6 MHz" : ne_kind == 5 ? "On this channel until you change it" : "Any DMR talk group number", C_DIM, C_CARD);
	gfx_text_c(&f_tiny, SAFE_W / 2, 262, ne_kind == 1 || ne_kind == 3 ? "#: + / -   OK: save   Back: delete" : "OK: save   Back: delete", C_DIM, C_BG);
}
static void nument_open(int kind)
{
	ne_kind = kind;
	if (kind == 1) { int32_t o = custom_offs(); ne_neg = o < 0; ne_val = (uint32_t)(o < 0 ? -o : o) / 1000; }
	else if (kind == 3) { int m = tz_custom(); ne_neg = m < 0; if (m < 0) m = -m; ne_val = (uint32_t)(m / 60 * 100 + m % 60); }
	else if (kind == 4) { uint32_t k = aprs_custom_khz(); ne_val = k ? k : radio_aprs_hz() / 1000; ne_nd = 6; ne_fresh = 1; }	// the one in use to start
	else if (kind == 5) ne_val = ne_seed;	// Quick settings: a talk group on this channel, for now (PR #153)
	else ne_val = custom_tg();
	screen = S_APP; app_id = A_NUMENT; nument_draw();
}
static void nument_key(int k)
{
	if (ne_kind == 4) {		// 1.5.1 (#111): the APRS frequency
		if (k >= K_0 && k <= K_9) { if (ne_fresh) ne_val = 0, ne_nd = 0, ne_fresh = 0; if (ne_nd < 6) { ne_val = ne_val * 10 + (uint32_t)(k - K_0); ne_nd++; } nument_draw(); return; }
		if (k == K_BACK && ne_nd) { ne_val /= 10; ne_nd--; ne_fresh = 0; nument_draw(); return; }
		if (k == K_OK) {		// 4 or 5 digits are the rest zero: 14463 is 144.630
			uint32_t v = ne_val; for (int d = ne_nd; d < 6; d++) v *= 10;
			if (ne_nd < 4 || v < 144000 || v > 148000) { toast("144.000 to 148.000 MHz"); return; }
			aprs_custom_set(v); settings_dirty(); settings_apply(SET_APRSF); nument_want = 0; toast("APRS frequency saved");
		} else if (k != K_BACK) return;
		if (settings[SET_APRSF].v == APRS_CUSTOM && !aprs_custom_khz()) { settings[SET_APRSF].v = aprsf_last; settings_apply(SET_APRSF); }	// left with none: the list's again
		screen = S_SETTINGS; settings_draw();
		return;
	}
	if (k >= K_0 && k <= K_9) { uint32_t m = ne_kind == 1 ? 99999 : ne_kind == 3 ? 1400 : 16777215; uint32_t v = ne_val * 10 + (uint32_t)(k - K_0); if (v <= m) ne_val = v; nument_draw(); return; }
	if (k == K_HASH && (ne_kind == 1 || ne_kind == 3)) { ne_neg = !ne_neg; nument_draw(); return; }
	if ((k == K_UP || k == K_DOWN) && ne_kind == 3) {	// 1.5: the next offset in use, up or down
		int m = ne_minutes(), n = (int)(sizeof utc_offs / sizeof utc_offs[0]), j;
		if (k == K_UP) { for (j = 0; j < n && utc_offs[j] <= m; j++) ; if (j < n) ne_set_minutes(utc_offs[j]); }
		else { for (j = n - 1; j >= 0 && utc_offs[j] >= m; j--) ; if (j >= 0) ne_set_minutes(utc_offs[j]); }
		nument_draw(); return;
	}
	if (k == K_BACK && ne_val) { ne_val /= 10; nument_draw(); return; }
	if (k == K_OK || k == K_BACK) {
		if (k == K_OK) {
			if (ne_kind == 1) { int32_t o = (int32_t)ne_val * 1000 * (ne_neg ? -1 : 1); memcpy(&saved.x[126], &o, 4); settings_dirty(); settings_apply(SET_OFFS); nument_want = 0; toast("Offset saved"); }
			else if (ne_kind == 3) {		// 1.3: the UTC offset, hours and minutes
				if (ne_val % 100 > 59 || ne_val > 1400) { toast("Minutes 00-59, up to 14:00"); return; }
				int16_t m = (int16_t)((int)(ne_val / 100 * 60 + ne_val % 100) * (ne_neg ? -1 : 1)); memcpy(&saved.x[137], &m, 2); settings_dirty(); nument_want = 0; toast("Time zone saved");
				if (gps.tod_ok) local_time();
				region_update(); status_bar();	// 1.5: the new time at once
			}
			else if (ne_kind == 5) {	// Quick settings (PR #153): on this channel until you change channel, as Contacts
				int d = radio_digital(); uint32_t top = d == 1 || d == 5 ? 16777215u : 65535u;
				if (!ne_val || ne_val > top) { toast(top > 65535 ? "1-16777215" : "1-65535"); return; }
				radio_dst_set(ne_val, 1); nument_want = 0; toast("Talk group on this channel\n(until you change channel)");
			}
			else if (ne_val) { memcpy(&saved.x[130], &ne_val, 4); settings_dirty(); settings_apply(SET_TG); nument_want = 0; toast("Talk group saved"); }
		}
		screen = S_SETTINGS; settings_draw();
	}
}
