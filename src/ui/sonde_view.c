// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: 400-406 MHz multi-protocol Radiosonde RX UI.
#include "sonde_view.h"
#include "chrome.h"
#include "clock.h"
#include "fonts.h"
#include "format.h"
#include "gfx.h"
#include "navigation.h"
#include "ui.h"
#include "../board.h"
#include "../fmath.h"
#include "../geo.h"
#include "../gps.h"
#include "../mini.h"
#include "../rf.h"
#include "../sonde/sonde.h"

#define toast ui_toast

static void ui_stamp_hms(uint8_t *h, uint8_t *m, uint8_t *s, uint8_t *valid)
{
	if (!clock_has_time()) { *valid = 0; return; }
	*h = rv.hour;
	*m = rv.minute;
	*s = gps.tod_ok ? gps.second : (uint8_t)((millis() / 1000u) % 60u);
	*valid = 1;
}


enum { SV_MON = 0, SV_PICK = 1, SV_HIST = 2 };
#define SONDE_HIST_VIS 3
static uint8_t  sonde_view = SV_MON;
static uint8_t  sonde_last_seq, sonde_last_hist_seq;
static int16_t  sonde_last_rssi = -999;
static uint32_t sonde_last_bad;
static char     sonde_entry[12];
static char     sonde_last_sub[12];
static int      sonde_pick_i;
static int      sonde_hist_cur, sonde_hist_top;

static void sonde_draw_rf_banner(void)
{
	const sonde_profile_t *pr = &sonde_profiles[sonde_st.type];
	gfx_round(CARD_X, 48, CARD_W, 50, 12, C_CARD, C_BG);
	char t[40], *p;
	if (sonde_entry[0]) {
		p = put_s(t, sonde_entry);
		put_s(p, "_");
	} else {
		p = put_freq(t, sonde_st.freq_hz, 3);
		put_s(p, " MHz");
	}
	gfx_text(&f_med, CARD_X + 10, 53, t, C_CYAN, C_CARD);

	p = put_u(t, sonde_st.step_hz / 1000u, 1, ' ');
	put_s(p, "k");
	gfx_text_r(&f_tiny, CARD_X + CARD_W - 10, 56, t, C_DIM, C_CARD);

	const char *b = (sonde_st.frames_ok && sonde_st.cur.type == sonde_st.type && sonde_st.cur.subtype[0])
	                ? sonde_st.cur.subtype : pr->badge;
	gfx_round(CARD_X + 10, 75, 64, 17, 5, C_ORANGE, C_CARD);
	gfx_text_c(&f_tiny, CARD_X + 42, 77, b, C_WHITE, C_ORANGE);

	gfx_round(CARD_X + 78, 75, 40, 17, 5, C_PURPLE, C_CARD);
	gfx_text_c(&f_tiny, CARD_X + 98, 77, pr->mod, C_WHITE, C_PURPLE);

	color_t bwc = pr->wide_25k ? C_BLUE : C_GREEN;
	gfx_round(CARD_X + 122, 75, 44, 17, 5, bwc, C_CARD);
	gfx_text_c(&f_tiny, CARD_X + 144, 77, pr->wide_25k ? "25k" : "12.5k", C_WHITE, bwc);
}

static void sonde_draw_rssi_bar(void)
{
	gfx_fill(CARD_X, 102, CARD_W, 24, C_BG);
	char t[32], *p = t;
	if (sonde_st.rssi_dbm <= -150) put_s(p, "--dBm");
	else {
		if (sonde_st.rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-sonde_st.rssi_dbm), 1, ' '); }
		else p = put_u(p, (uint32_t)sonde_st.rssi_dbm, 1, ' ');
		put_s(p, "dBm");
	}
	gfx_text(&f_tiny, CARD_X + 4, 107, t, C_TEXT, C_BG);

	int bars = (sonde_st.rssi_dbm + 125) / 6;
	if (bars < 0) bars = 0;
	if (bars > 10) bars = 10;
	for (int i = 0; i < 10; i++) {
		color_t c = i < bars ? (i >= 7 ? C_ORANGE : C_GREEN) : C_SEP;
		gfx_fill(CARD_X + 70 + i * 5, 109, 3, 9, c);
	}

	p = put_s(t, "OK:"); p = put_u(p, sonde_st.frames_ok, 1, ' ');
	p = put_s(p, " B:"); put_u(p, sonde_st.frames_bad, 1, ' ');
	gfx_text_r(&f_tiny, CARD_X + CARD_W - 4, 107, t, C_DIM, C_BG);
}

static void sonde_draw_picker(void)
{
	app_title("RSonde Type");
	gfx_round(CARD_X, 52, CARD_W, 218, 14, C_CARD, C_BG);
	int top = sonde_pick_i > 5 ? sonde_pick_i - 5 : 0;
	for (int row = 0; row < 8 && top + row < SONDE_COUNT; row++) {
		int idx = top + row;
		int y = 59 + row * 25;
		int sel = (idx == sonde_pick_i);
		if (sel) gfx_round(CARD_X + 6, y - 2, CARD_W - 12, 22, 6, C_SELBG, C_CARD);
		gfx_text(&f_small, CARD_X + 12, y, sonde_profiles[idx].name, SEL_TX(C_TEXT, sel), sel ? C_SELBG : C_CARD);
#if defined(__csky__)
		const char *bw_lbl = (idx == SONDE_M10 || idx == SONDE_M20) ? "25k*" : (sonde_profiles[idx].wide_25k ? "25k" : "12.5k");
		color_t bwc = (idx == SONDE_M10 || idx == SONDE_M20) ? C_DIM : (sonde_profiles[idx].wide_25k ? C_BLUE : C_GREEN);
		gfx_text_r(&f_tiny, CARD_X + CARD_W - 12, y + 3, bw_lbl, SEL_TX(bwc, sel), sel ? C_SELBG : C_CARD);
#else
		gfx_text_r(&f_tiny, CARD_X + CARD_W - 12, y + 3, sonde_profiles[idx].wide_25k ? "25k" : "12.5k",
		           SEL_TX(sonde_profiles[idx].wide_25k ? C_BLUE : C_GREEN, sel), sel ? C_SELBG : C_CARD);
#endif
	}
	gfx_text_c(&f_tiny, SAFE_W / 2, 284, "Up/Dn:Choose  OK:Select  Back", C_DIM, C_BG);
}

static color_t sonde_proto_color(sonde_type_t t)
{
	switch (t) {
	case SONDE_RS41:
	case SONDE_RS92:   return C_CYAN;
	case SONDE_DFM:    return C_ORANGE;
	case SONDE_M10:
	case SONDE_M20:    return C_PURPLE;
	case SONDE_IMET4:
	case SONDE_IMET54: return C_GREEN;
	default:           return C_BLUE;
	}
}

static void sonde_fmt_time(char *dst, const sonde_data_t *d)
{
	char *p = dst;
	if (d->ts_valid) {
		p = put_u(p, d->ts_h, 2, '0'); *p++ = ':';
		p = put_u(p, d->ts_m, 2, '0'); *p++ = ':';
		put_u(p, d->ts_s, 2, '0');
	} else {
		uint32_t age = (millis() - d->ts_ms) / 1000u;
		if (age >= 60u) {
			p = put_u(p, age / 60u, 1, ' '); *p++ = 'm';
			p = put_u(p, age % 60u, 2, '0'); *p++ = 's'; *p = 0;
		} else {
			p = put_u(p, age, 1, ' '); *p++ = 's'; *p = 0;
		}
	}
}

static void sonde_hist_clamp(void)
{
	if (sonde_st.hist_n == 0) { sonde_hist_cur = 0; sonde_hist_top = 0; return; }
	if (sonde_hist_cur < 0) sonde_hist_cur = 0;
	if (sonde_hist_cur >= sonde_st.hist_n) sonde_hist_cur = sonde_st.hist_n - 1;
	if (sonde_hist_cur < sonde_hist_top) sonde_hist_top = sonde_hist_cur;
	if (sonde_hist_cur >= sonde_hist_top + SONDE_HIST_VIS) sonde_hist_top = sonde_hist_cur - SONDE_HIST_VIS + 1;
	int max_top = sonde_st.hist_n > SONDE_HIST_VIS ? sonde_st.hist_n - SONDE_HIST_VIS : 0;
	if (sonde_hist_top > max_top) sonde_hist_top = max_top;
	if (sonde_hist_top < 0) sonde_hist_top = 0;
}

static void sonde_draw_hist_card(int slot, int idx)
{
	const int ix = CARD_X + 5;
	const int iw = CARD_W - 14;
	const int iy = 52 + slot * 73;
	const int ih = 70;
	int sel = (idx == sonde_hist_cur);
	const sonde_data_t *d = &sonde_st.hist[idx];
	color_t acc = sonde_proto_color(d->type);
	color_t body_bg = sel ? C_SELBG : C_BG;

	if (sel) gfx_round_ring(ix, iy, iw, ih, 8, 1, acc, body_bg, C_CARD);
	else     gfx_round(ix, iy, iw, ih, 8, body_bg, C_CARD);

	char hdr[20], *hp;
	sonde_type_t dt = d->type < SONDE_COUNT ? d->type : SONDE_RS41;
	const char *badge = d->subtype[0] ? d->subtype : sonde_profiles[dt].badge;
	strncpy(hdr, badge, 11);
	hdr[11] = 0;
	if (d->rx_count > 1u) {
		hp = hdr + strlen(hdr);
		*hp++ = ' ';
		*hp++ = 'x';
		put_u(hp, d->rx_count, 1, ' ');
	}
	char ts[16];
	sonde_fmt_time(ts, d);

	if (sel) {
		gfx_round_tb(ix + 1, iy + 1, iw - 2, 19, 7, acc, body_bg, 1, 0);
		gfx_text(&f_tiny, ix + 6, iy + 3, hdr, C_WHITE, acc);
		gfx_text_r(&f_tiny, ix + iw - 5, iy + 3, ts, C_WHITE, acc);
	} else {
		gfx_round_tb(ix + 1, iy + 1, iw - 2, 19, 7, C_GROUP, body_bg, 1, 0);
		gfx_fill(ix + 2, iy + 3, 3, 15, acc);
		gfx_text(&f_tiny, ix + 8, iy + 3, hdr, acc, C_GROUP);
		gfx_text_r(&f_tiny, ix + iw - 5, iy + 3, ts, C_DIM, C_GROUP);
	}

	char t[40], *p = put_s(t, d->id[0] ? d->id : "SONDE");
	p = put_s(p, " #");
	put_u(p, d->frame_num, 1, ' ');
	gfx_text(&f_tiny, ix + 6, iy + 23, t, SEL_TX(C_TEXT, sel), body_bg);

	uint32_t fhz = d->freq_hz ? d->freq_hz : sonde_profiles[d->type].def_hz;
	put_freq(t, fhz, 3);
	gfx_text_r(&f_tiny, ix + iw - 5, iy + 23, t, SEL_TX(C_CYAN, sel), body_bg);

	gfx_fill(ix + 6, iy + 40, iw - 12, 1, sel ? C_GROUP : C_SEP);

	if (d->fix_ok) {
		p = put_u(t, (uint32_t)(d->alt_m < 0 ? 0 : d->alt_m), 1, ' ');
		p = put_s(p, "m ");
		int16_t cl = d->climb_cm_s;
		if (cl >= 0) *p++ = '+';
		else { *p++ = '-'; cl = (int16_t)(-cl); }
		p = put_u(p, (uint32_t)(cl / 100), 1, ' ');
		*p++ = '.';
		p = put_u(p, (uint32_t)((cl % 100) / 10), 1, '0');
		put_s(p, "m/s");
		gfx_text(&f_tiny, ix + 6, iy + 45, t, SEL_TX(C_TEXT, sel), body_bg);
	} else {
		gfx_text(&f_tiny, ix + 6, iy + 45, "GPS: No fix", SEL_TX(C_DIM, sel), body_bg);
	}

	if (d->temp_c_x10 != -32768) {
		p = t;
		int16_t tc = d->temp_c_x10;
		if (tc < 0) { *p++ = '-'; tc = (int16_t)(-tc); }
		p = put_u(p, (uint32_t)(tc / 10), 1, ' '); *p++ = '.';
		p = put_u(p, (uint32_t)(tc % 10), 1, '0');
		put_s(p, "C");
		gfx_text_r(&f_tiny, ix + iw - 5, iy + 45, t, SEL_TX(C_YELLOW, sel), body_bg);
	} else if (d->fix_ok) {
		char loc[10];
		geo_locator(d->lat_e5, d->lon_e5, 6, loc);
		gfx_text_r(&f_tiny, ix + iw - 5, iy + 45, loc, SEL_TX(C_CYAN, sel), body_bg);
	} else {
		p = t;
		if (d->rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-d->rssi_dbm), 1, ' '); }
		else p = put_u(p, (uint32_t)d->rssi_dbm, 1, ' ');
		put_s(p, "dBm");
		gfx_text_r(&f_tiny, ix + iw - 5, iy + 45, t, SEL_TX(C_DIM, sel), body_bg);
	}

	gfx_fill(ix + 6, iy + ih - 3, iw - 12, 2, acc);
}

static void sonde_draw_hist(int full)
{
	if (full) {
		gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
		status_bar();
		gfx_text(&f_med, CARD_X + 6, 24, "RSonde Hist", C_TEXT, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 282, "Up/Dn:Scroll  OK:Tune  #:Nav", C_DIM, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 297, "P1/P2:Page  *:Clr  Back", C_DIM, C_BG);
	}

	char cnt[10], *p = put_u(cnt, sonde_st.hist_n, 1, ' ');
	put_s(p, "/10");
	color_t pc = sonde_st.hist_n ? C_BLUE : C_SEP;
	gfx_round(SAFE_W - 48, 24, 44, 18, 6, pc, C_BG);
	gfx_text_c(&f_tiny, SAFE_W - 26, 27, cnt, C_WHITE, pc);

	gfx_round(CARD_X, 48, CARD_W, 226, 12, C_CARD, C_BG);
	if (sonde_st.hist_n == 0) {
		gfx_text_c(&f_small, SAFE_W / 2, 130, "No sondes decoded", C_TEXT, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 156, "Last 10 decoded sondes", C_DIM, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 174, "will appear here", C_DIM, C_CARD);
		return;
	}

	sonde_hist_clamp();
	for (int slot = 0; slot < SONDE_HIST_VIS && sonde_hist_top + slot < sonde_st.hist_n; slot++) {
		sonde_draw_hist_card(slot, sonde_hist_top + slot);
	}

	if (sonde_st.hist_n > SONDE_HIST_VIS) {
		const int sb_x = CARD_X + CARD_W - 7;
		const int sb_y = 54;
		const int sb_h = 212;
		gfx_fill(sb_x, sb_y, 3, sb_h, C_SEP);
		int th = (sb_h * SONDE_HIST_VIS) / sonde_st.hist_n;
		if (th < 20) th = 20;
		int ty = sb_y + ((sb_h - th) * sonde_hist_top) / (sonde_st.hist_n - SONDE_HIST_VIS);
		gfx_fill(sb_x, ty, 3, th, C_CYAN);
	}
}

static void sonde_draw(int full)
{
	if (sonde_view == SV_PICK) { sonde_draw_picker(); return; }
	if (sonde_view == SV_HIST) { sonde_draw_hist(full); return; }
	if (full) {
		gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
		status_bar();
		gfx_text(&f_med, CARD_X + 6, 24, "RSonde", C_TEXT, C_BG);
		gfx_round(SAFE_W - 60, 24, 56, 18, 6, C_BLUE, C_BG);
		gfx_text_c(&f_tiny, SAFE_W - 32, 27, "RX ONLY", C_WHITE, C_BLUE);
		sonde_draw_rf_banner();
	}
	sonde_draw_rssi_bar();
	gfx_round(CARD_X, 130, CARD_W, 138, 14, C_CARD, C_BG);

	if (sonde_st.frames_ok == 0) {
		gfx_text_c(&f_small, SAFE_W / 2, 174, sonde_profiles[sonde_st.type].name, C_TEXT, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 198, "Listening...", C_DIM, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 216, "P1/P2:Step Type   #:All Types", C_DIM, C_CARD);
	} else {
		const sonde_data_t *d = &sonde_st.cur;
		uint32_t age_s = (millis() - d->ts_ms) / 1000u;
		char t[48], *p = put_s(t, d->id[0] ? d->id : "SONDE");
		p = put_s(p, " #");
		put_u(p, d->frame_num, 1, ' ');
		gfx_text(&f_tiny, CARD_X + 10, 140, t, C_TEXT, C_CARD);

		if (age_s >= 15u) {
			p = put_s(t, "LOST "); put_u(p, age_s, 1, ' ');
			gfx_round(CARD_X + CARD_W - 60, 137, 52, 16, 5, C_ORANGE, C_CARD);
			gfx_text_c(&f_tiny, CARD_X + CARD_W - 34, 139, t, C_WHITE, C_ORANGE);
		} else {
			gfx_round(CARD_X + CARD_W - 56, 137, 48, 16, 5, C_GREEN, C_CARD);
			gfx_text_c(&f_tiny, CARD_X + CARD_W - 32, 139, "CRC OK", C_WHITE, C_GREEN);
		}

		if (d->fix_ok) {
			p = put_s(t, "LAT "); p = put_fix(p, d->lat_e5, 5);
			gfx_text(&f_small, CARD_X + 10, 158, t, C_WHITE, C_CARD);
			char loc[10];
			geo_locator(d->lat_e5, d->lon_e5, 6, loc);
			gfx_text_r(&f_tiny, CARD_X + CARD_W - 10, 160, loc, C_CYAN, C_CARD);

			p = put_s(t, "LON "); p = put_fix(p, d->lon_e5, 5);
			gfx_text(&f_small, CARD_X + 10, 175, t, C_WHITE, C_CARD);
			const char *ph = sonde_st.burst ? "BURST" : (d->climb_cm_s < -150 ? "DESC" : "ASC");
			color_t phc = sonde_st.burst ? C_RED : (d->climb_cm_s < -150 ? C_ORANGE : C_GREEN);
			gfx_text_r(&f_tiny, CARD_X + CARD_W - 10, 177, ph, phc, C_CARD);
		} else {
			gfx_text(&f_small, CARD_X + 10, 164,
			         d->type == SONDE_RS92 ? "GPS: Ephemeris req" : "GPS: Searching...", C_DIM, C_CARD);
		}

		p = put_s(t, "ALT "); p = put_u(p, (uint32_t)(d->alt_m < 0 ? 0 : d->alt_m), 1, ' ');
		put_s(p, " m");
		gfx_text(&f_small, CARD_X + 10, 196, t, C_WHITE, C_CARD);

		int16_t cl = d->climb_cm_s;
		p = t;
		if (cl >= 0) *p++ = '+'; else { *p++ = '-'; cl = (int16_t)(-cl); }
		p = put_u(p, (uint32_t)(cl / 100), 1, ' ');
		*p++ = '.';
		p = put_u(p, (uint32_t)((cl % 100) / 10), 1, '0');
		put_s(p, " m/s");
		gfx_text_r(&f_small, CARD_X + CARD_W - 10, 198, t, d->climb_cm_s >= 0 ? C_GREEN : C_ORANGE, C_CARD);

		if (d->temp_c_x10 != -32768 || d->pressure_x10) {
			p = t;
			if (d->temp_c_x10 != -32768) {
				int16_t tc = d->temp_c_x10;
				if (tc < 0) { *p++ = '-'; tc = (int16_t)(-tc); }
				p = put_u(p, (uint32_t)(tc / 10), 1, ' '); *p++ = '.';
				p = put_u(p, (uint32_t)(tc % 10), 1, '0'); p = put_s(p, "C ");
			}
			if (d->humidity != 0xFF) { p = put_u(p, d->humidity, 1, ' '); p = put_s(p, "% "); }
			if (d->pressure_x10) { p = put_fix(p, d->pressure_x10, 1); put_s(p, "hPa"); }
			gfx_text(&f_tiny, CARD_X + 10, 220, t, C_YELLOW, C_CARD);
		} else {
			uint32_t kmh = ((uint32_t)d->speed_cm_s * 36u) / 1000u;
			p = put_s(t, "SPD "); p = put_u(p, kmh, 1, ' '); p = put_s(p, "km/h SAT ");
			p = put_u(p, d->sats, 1, ' ');
			if (d->batt_mv) { p = put_s(p, " "); p = put_fix(p, d->batt_mv / 100, 1); put_s(p, "V"); }
			gfx_text(&f_tiny, CARD_X + 10, 220, t, C_TEXT, C_CARD);
		}

		if (d->fix_ok && (gps.fix || gps.had_fix)) {
			uint32_t dist_m = geo_metres_e5(gps.lat_e5, gps.lon_e5, d->lat_e5, d->lon_e5);
			int brg = geo_bearing_e5(gps.lat_e5, gps.lon_e5, d->lat_e5, d->lon_e5);
			double dalt = (double)d->alt_m - (gps.alt_ok ? (double)gps.alt_dm * 0.1 : 0.0);
			int el = (int)(m_atan2(dalt, (double)(dist_m ? dist_m : 1u)) * (180.0 / M_PI_D));
			p = put_fix(t, (int32_t)(dist_m / 100u), 1);
			p = put_s(p, "km "); p = put_u(p, (uint32_t)brg, 1, ' ');
			p = put_s(p, "d EL");
			if (el < 0) { *p++ = '-'; el = -el; }
			p = put_u(p, (uint32_t)el, 1, ' ');
			p = put_s(p, "d ");
			p = put_u(p, age_s, 1, ' ');
			put_s(p, "s");
			gfx_text(&f_tiny, CARD_X + 10, 242, t, C_CYAN, C_CARD);
		} else {
			p = put_s(t, "AGE "); p = put_u(p, age_s, 1, ' ');
			put_s(p, "s  *:Nav (need GPS)");
			gfx_text(&f_tiny, CARD_X + 10, 242, t, C_DIM, C_CARD);
		}
	}
	gfx_text_c(&f_tiny, SAFE_W / 2, 282, "P1/P2:Type  #:List  Up/Dn:Freq", C_DIM, C_BG);
	gfx_text_c(&f_tiny, SAFE_W / 2, 297, "OK:Hist  *:Nav  0-9:Freq  Back", C_DIM, C_BG);
}

void sonde_ui_open(void)
{
	if (sonde_st.active) { sonde_draw(1); return; }
	if (!sonde_st.freq_hz) sonde_st.freq_hz = sonde_profiles[sonde_st.type].def_hz;
	if (!sonde_st.step_hz) sonde_st.step_hz = 10000u;
	sonde_entry[0] = 0;
	sonde_last_sub[0] = 0;
	sonde_view = SV_MON;
	sonde_pick_i = (int)sonde_st.type;
	sonde_hist_cur = 0;
	sonde_hist_top = 0;
	sonde_last_seq = sonde_st.seq;
	sonde_last_hist_seq = sonde_st.hist_seq;
	sonde_last_rssi = -999;
	sonde_enter(sonde_st.type, sonde_st.freq_hz);
	sonde_draw(1);
}

void sonde_ui_leave(void)
{
	sonde_entry[0] = 0;
	sonde_view = SV_MON;
	sonde_leave();
}

int sonde_ui_back(void)
{
	if (sonde_entry[0]) {
		sonde_entry[strlen(sonde_entry) - 1] = 0;
		sonde_draw_rf_banner();
		return 1;
	}
	if (sonde_view == SV_PICK || sonde_view == SV_HIST) {
		sonde_view = SV_MON;
		sonde_draw(1);
		return 1;
	}
	return 0;
}

static void sonde_entry_commit(void)
{
	uint32_t hz = ui_parse_mhz(sonde_entry);
	sonde_entry[0] = 0;
	if (hz >= 16000000u && hz <= rf_rx_max()) sonde_set_freq(hz);
	else toast("Out of radio range");
	sonde_draw(1);
}

void sonde_ui_key(int k)
{
	if (sonde_view == SV_PICK) {
		if (k == K_UP || k == K_DOWN) {
			sonde_pick_i = (sonde_pick_i + (k == K_UP ? SONDE_COUNT - 1 : 1)) % SONDE_COUNT;
			sonde_draw_picker();
		} else if (k == K_OK) {
			sonde_view = SV_MON;
			sonde_set_type((sonde_type_t)sonde_pick_i);
			sonde_draw(1);
		}
		return;
	}
	if (sonde_view == SV_HIST) {
		if (k == K_UP || k == K_DOWN) {
			if (sonde_st.hist_n > 1) {
				sonde_hist_cur = (sonde_hist_cur + (k == K_UP ? sonde_st.hist_n - 1 : 1)) % sonde_st.hist_n;
				sonde_hist_clamp();
				sonde_draw_hist(0);
			}
		} else if (k == K_P1 || k == K_P2) {
			if (sonde_st.hist_n > 1) {
				sonde_hist_cur += (k == K_P2) ? SONDE_HIST_VIS : -SONDE_HIST_VIS;
				sonde_hist_clamp();
				sonde_draw_hist(0);
			}
		} else if (k == K_OK) {
			if (sonde_st.hist_n > 0) {
				sonde_data_t sel = sonde_st.hist[sonde_hist_cur];
				sonde_set_type(sel.type);
				if (sel.freq_hz) sonde_set_freq(sel.freq_hz);
				sonde_st.cur = sel;
				sonde_st.frames_ok = sel.rx_count ? sel.rx_count : 1;
				sonde_view = SV_MON;
				sonde_draw(1);
			}
		} else if (k == K_HASH) {
			if (sonde_st.hist_n > 0 && sonde_st.hist[sonde_hist_cur].fix_ok) {
				const sonde_data_t *d = &sonde_st.hist[sonde_hist_cur];
				nav_goto(2, d->id[0] ? d->id : "SONDE", d->lat_e5, d->lon_e5);
			} else {
				toast("No sonde GPS fix");
			}
		} else if (k == K_STAR) {
			sonde_clear_history();
			sonde_hist_cur = 0;
			sonde_hist_top = 0;
			sonde_draw_hist(0);
			toast("History cleared");
		}
		return;
	}
	if (sonde_entry[0]) {
		int n = (int)strlen(sonde_entry);
		if (k >= K_0 && k <= K_9 && n < 10) {
			sonde_entry[n] = (char)('0' + k - K_0);
			sonde_entry[n + 1] = 0;
			sonde_draw_rf_banner();
		} else if (k == K_STAR && n < 10) {
			int dot = 0;
			for (int i = 0; i < n; i++) if (sonde_entry[i] == '.') dot = 1;
			if (!dot) { sonde_entry[n] = '.'; sonde_entry[n + 1] = 0; sonde_draw_rf_banner(); }
		} else if (k == K_OK || k == K_HASH) {
			sonde_entry_commit();
		}
		return;
	}
	if (k == K_HASH) {
		sonde_view = SV_PICK;
		sonde_pick_i = (int)sonde_st.type;
		sonde_draw_picker();
	} else if (k == K_P1 || k == K_P2) {
		int nt = ((int)sonde_st.type + (k == K_P2 ? 1 : SONDE_COUNT - 1)) % SONDE_COUNT;
		sonde_set_type((sonde_type_t)nt);
		sonde_draw(1);
	} else if (k == K_UP || k == K_DOWN) {
		sonde_step_freq(k == K_UP ? 1 : -1);
		sonde_draw(1);
	} else if (k == K_OK) {
		sonde_hist_cur = 0;
		sonde_hist_clamp();
		sonde_view = SV_HIST;
		sonde_draw(1);
	} else if (k == K_SK1) {
		sonde_st.step_hz = (sonde_st.step_hz == 10000u) ? 100000u :
		                   (sonde_st.step_hz == 100000u) ? 1000u : 10000u;
		sonde_draw_rf_banner();
		toast(sonde_st.step_hz == 100000u ? "Step 100 kHz" :
		      sonde_st.step_hz == 1000u ? "Step 1 kHz" : "Step 10 kHz");
	} else if (k == K_STAR) {
		if (sonde_st.frames_ok && sonde_st.cur.fix_ok) {
			nav_goto(2, sonde_st.cur.id[0] ? sonde_st.cur.id : "SONDE", sonde_st.cur.lat_e5, sonde_st.cur.lon_e5);
		} else {
			toast("No sonde GPS fix yet");
		}
	} else if (k >= K_0 && k <= K_9) {
		sonde_entry[0] = (char)('0' + k - K_0);
		sonde_entry[1] = 0;
		sonde_draw_rf_banner();
	}
}

void sonde_ui_tick(uint32_t ms)
{
	static uint32_t sonde_age_ms;
	sonde_tick(ms);
	if (sonde_st.hist_seq != sonde_last_hist_seq) {
		if (sonde_st.hist_n > 0 && !sonde_st.hist[0].ts_valid) {
			ui_stamp_hms(&sonde_st.hist[0].ts_h, &sonde_st.hist[0].ts_m, &sonde_st.hist[0].ts_s, &sonde_st.hist[0].ts_valid);
		}
		sonde_last_hist_seq = sonde_st.hist_seq;
		if (sonde_view == SV_HIST) {
			sonde_hist_clamp();
			sonde_age_ms = 0;
			sonde_draw_hist(0);
		}
	}
	if (sonde_view == SV_PICK) return;
	if (sonde_view == SV_HIST) {
		if (sonde_st.hist_n && (sonde_age_ms += ms) >= 1000u) {
			sonde_age_ms = 0;
			int need_age = 0;
			for (int slot = 0; slot < SONDE_HIST_VIS && sonde_hist_top + slot < sonde_st.hist_n; slot++) {
				if (!sonde_st.hist[sonde_hist_top + slot].ts_valid) { need_age = 1; break; }
			}
			if (need_age) sonde_draw_hist(0);
		}
		return;
	}
	if (sonde_st.seq != sonde_last_seq) {
		sonde_last_seq = sonde_st.seq;
		sonde_age_ms = 0;
		if (strcmp(sonde_last_sub, sonde_st.cur.subtype) != 0) {
			strncpy(sonde_last_sub, sonde_st.cur.subtype, sizeof(sonde_last_sub) - 1);
			sonde_last_sub[sizeof(sonde_last_sub) - 1] = 0;
			sonde_draw_rf_banner();
		}
		sonde_draw(0);
	} else if (sonde_st.frames_ok && (sonde_age_ms += ms) >= 1000u) {
		sonde_age_ms = 0;
		sonde_draw(0);
	} else if (sonde_st.rssi_dbm != sonde_last_rssi || sonde_st.frames_bad != sonde_last_bad) {
		sonde_last_rssi = sonde_st.rssi_dbm;
		sonde_last_bad = sonde_st.frames_bad;
		sonde_draw_rssi_bar();
	}
}
void sonde_ui_draw_full(void) { sonde_draw(1); }
