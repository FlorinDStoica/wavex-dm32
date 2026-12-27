// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: 433.92 MHz narrowband ISM RX UI (zero-flicker single-pass scanline rendering).
#include "ism433_view.h"
#include "chrome.h"
#include "clock.h"
#include "fonts.h"
#include "format.h"
#include "gfx.h"
#include "ui.h"
#include "../board.h"
#include "../gps.h"
#include "../ism/ism433.h"
#include "../mini.h"
#include "../rf.h"

#define toast ui_toast

static void ui_stamp_hms(uint8_t *h, uint8_t *m, uint8_t *s, uint8_t *valid)
{
	if (!clock_has_time()) { *valid = 0; return; }
	*h = rv.hour;
	*m = rv.minute;
	*s = gps.tod_ok ? gps.second : (uint8_t)((millis() / 1000u) % 60u);
	*valid = 1;
}

enum { RV_CHSEL = 0, RV_MON = 1, RV_CFG = 2, RV_HIST = 3 };
#define ISM_HIST_VIS 3
static uint8_t ism_view = RV_MON;
static int ism_hist_sel, ism_hist_cur, ism_hist_top, ism_cfg_row;
static int ism_chsel_last = -1, ism_chsel_top = -1;
static int ism_cfg_last = -1, ism_cfg_top = -1;
static uint8_t ism_hist_last_n;
static uint8_t ism_last_seq;
static int16_t ism_last_rssi = -999;
static uint32_t ism_last_pkts;
static char    ism_entry[12];

static char *ism_put_hex_u32(char *p, uint32_t v, int nibs)
{
	for (int i = nibs - 1; i >= 0; i--) {
		uint8_t d = (uint8_t)((v >> (i * 4)) & 0xFu);
		*p++ = (char)(d < 10 ? '0' + d : 'A' + d - 10);
	}
	*p = 0;
	return p;
}

static char *ism_put_s10(char *p, int16_t v10)
{
	if (v10 < 0) { *p++ = '-'; v10 = (int16_t)(-v10); }
	p = put_u(p, (uint32_t)(v10 / 10), 1, ' ');
	*p++ = '.';
	return put_u(p, (uint32_t)(v10 % 10), 1, '0');
}

static void ism_draw_header_pill(void)
{
	const char *lbl = "RX";
	gfx_item_t it = { &f_tiny, (int16_t)(SAFE_W - 24 - gfx_text_w(&f_tiny, lbl) / 2), 27, C_WHITE, lbl };
	gfx_text_round(SAFE_W - 44, 24, 40, 18, 6, C_GREEN, C_BG, &it, 1);
}

static void ism_draw_rf_banner(void)
{
	uint8_t idx = ism_st.ch_idx < ism_chan_count ? ism_st.ch_idx : 0;
	const ism_chan_t *ch = &ism_channels[idx];

	char ft[40], *p;
	uint32_t base_hz = ism_st.freq_hz ? ism_st.freq_hz : ch->freq_hz;
	uint32_t f_hz = (uint32_t)((int32_t)base_hz + ism_cfg.freq_trim_hz);
	if (ism_entry[0]) {
		p = put_s(ft, ism_entry);
		put_s(p, "_");
	} else {
		p = put_freq(ft, f_hz, 4);
		put_s(p, " MHz");
	}

#if defined(__csky__)
	const char *ms = ch->mod_type == ISM_MOD_OOK ? "OOK" : ch->mod_type == ISM_MOD_ASK ? "ASK" : "2FSK*";
	color_t mc = ch->mod_type == ISM_MOD_2FSK ? C_DIM : C_ORANGE;
#else
	const char *ms = ch->mod_type == ISM_MOD_OOK ? "OOK" : ch->mod_type == ISM_MOD_ASK ? "ASK" : "2FSK";
	color_t mc = C_ORANGE;
#endif
	const char *bw = "25k";

	gfx_item_t it[4] = {
		{ &f_small, (int16_t)(CARD_X + 10), 53, C_TEXT, ch->name },
		{ &f_small, (int16_t)(CARD_X + 10), 74, C_CYAN, ft },
		{ &f_tiny, (int16_t)(CARD_X + CARD_W - 57 - gfx_text_w(&f_tiny, ms) / 2), 75, C_WHITE, ms },
		{ &f_tiny, (int16_t)(CARD_X + CARD_W - 20 - gfx_text_w(&f_tiny, bw) / 2), 75, C_WHITE, bw },
	};

	color_t row[CARD_W];
	for (int dy = 0; dy < 50; dy++) {
		int e = dy < 12 ? dy : (49 - dy < 12 ? 49 - dy : 12);
		gfx_round_row(row, CARD_W, 12, e, C_CARD, C_BG);
		if (dy >= 25 && dy < 42) {
			int py = dy - 25;
			int pe = py < 5 ? py : (16 - py < 5 ? 16 - py : 5);
			gfx_round_row_over(row + (CARD_W - 76), 38, 5, pe, mc);
			gfx_round_row_over(row + (CARD_W - 34), 28, 5, pe, C_BLUE);
		}
		gfx_text_row(row, CARD_X, 48 + dy, CARD_W, it, 4);
		gfx_row(CARD_X, 48 + dy, row, CARD_W);
	}
}

static void ism_draw_rssi_bar(void)
{
	char dt[20], ct[28], *p = dt;
	if (ism_st.rssi_dbm <= -150) put_s(p, "--dBm");
	else {
		if (ism_st.rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-ism_st.rssi_dbm), 1, ' '); }
		else p = put_u(p, (uint32_t)ism_st.rssi_dbm, 1, ' ');
		put_s(p, "dBm");
	}
	p = put_s(ct, "P:"); p = put_u(p, ism_st.rx_packets, 1, ' ');
	p = put_s(p, " OK:"); put_u(p, ism_st.rx_decoded, 1, ' ');

	int bars = (ism_st.rssi_dbm + 125) / 6;
	if (bars < 0) bars = 0;
	if (bars > 10) bars = 10;

	gfx_item_t it[2] = {
		{ &f_tiny, (int16_t)(CARD_X + 4), 107, C_TEXT, dt },
		{ &f_tiny, (int16_t)(CARD_X + CARD_W - 4 - gfx_text_w(&f_tiny, ct)), 107, C_DIM, ct },
	};

	color_t row[CARD_W];
	for (int dy = 0; dy < 24; dy++) {
		for (int x = 0; x < CARD_W; x++) row[x] = C_BG;
		if (dy >= 7 && dy < 16) {
			for (int i = 0; i < 10; i++) {
				color_t c = i < bars ? (i >= 7 ? C_ORANGE : C_GREEN) : C_SEP;
				int bx = 70 + i * 5;
				row[bx] = c; row[bx + 1] = c; row[bx + 2] = c;
			}
		}
		gfx_text_row(row, CARD_X, 102 + dy, CARD_W, it, 2);
		gfx_row(CARD_X, 102 + dy, row, CARD_W);
	}
}

static void ism_draw_mon(int full)
{
	if (full) {
		if (!ui_app_repainting()) gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
		status_bar();
		gfx_text(&f_med, CARD_X + 6, 24, "ISM433", C_TEXT, C_BG);
		ism_draw_header_pill();
		ism_draw_rf_banner();
		gfx_text_c(&f_tiny, SAFE_W / 2, 282, "OK:Config  Up/Dn:Ch  0-9:Freq", C_DIM, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 297, "P1/P2:Hist  *:Clr  #:Chans  Back", C_DIM, C_BG);
	}
	ism_draw_rssi_bar();

	color_t row[CARD_W];
	if (ism_st.hist_n == 0) {
		const char *l1 = "Listening...";
		const char *l2 = "Up/Dn: Ch  0-9:Freq  OK:Config";
		gfx_item_t it[2] = {
			{ &f_small, (int16_t)(SAFE_W / 2 - gfx_text_w(&f_small, l1) / 2), 180, C_DIM, l1 },
			{ &f_tiny, (int16_t)(SAFE_W / 2 - gfx_text_w(&f_tiny, l2) / 2), 204, C_DIM, l2 },
		};
		for (int dy = 0; dy < 138; dy++) {
			int e = dy < 14 ? dy : (137 - dy < 14 ? 137 - dy : 14);
			gfx_round_row(row, CARD_W, 14, e, C_CARD, C_BG);
			gfx_text_row(row, CARD_X, 130 + dy, CARD_W, it, 2);
			gfx_row(CARD_X, 130 + dy, row, CARD_W);
		}
		return;
	}

	if (ism_hist_sel >= ism_st.hist_n) ism_hist_sel = 0;
	const ism_result_t *r = &ism_st.hist[ism_hist_sel];
	color_t cc = r->crc_ok ? C_GREEN : C_YELLOW;
	const char *bl = r->crc_ok ? "CRC OK" : "RAW";

	char idt[48], *p;
	if (r->id <= 0xFFu && r->dec_id != ISM_DEC_RAW) {
		p = put_s(idt, "ID:");
		p = put_u(p, r->id, 1, ' ');
		*p++ = '/';
		p = ism_put_hex_u32(p, r->id, 2);
	} else {
		p = put_s(idt, "ID: 0x");
		p = ism_put_hex_u32(p, r->id, r->id > 0xFFu ? 5 : 2);
	}
	if (r->channel) { p = put_s(p, "  CH "); p = put_u(p, r->channel, 1, ' '); }
	if (r->battery_ok != ISM_BATT_NA) { p = put_s(p, r->battery_ok ? "  BAT OK" : "  BAT LO"); }
	if (r->rx_count > 1u) { p = put_s(p, " x"); p = put_u(p, r->rx_count, 1, ' '); }

	char valt[36];
	if (r->temp_c_x10 != ISM_TEMP_NA) {
		int16_t tv = ism_cfg.temp_f ? (int16_t)(r->temp_c_x10 * 9 / 5 + 320) : r->temp_c_x10;
		p = ism_put_s10(valt, tv);
		p = put_s(p, ism_cfg.temp_f ? " F" : " C");
		if (r->humidity != ISM_HUM_NA) {
			p = put_s(p, "   ");
			p = put_u(p, r->humidity, 1, ' ');
			put_s(p, " %");
		}
	} else {
		put_s(valt, r->state[0] ? r->state : "OK");
	}

	char rawt[40];
	p = put_s(rawt, "RAW ");
	uint8_t nb = (uint8_t)((r->raw_bits + 7u) >> 3);
	if (nb > 7) nb = 7;
	for (uint8_t i = 0; i < nb; i++) {
		p = ism_put_hex_u32(p, r->raw[i], 2);
		if (i + 1 < nb) *p++ = ' ';
	}
	*p = 0;

	char ft[48];
	uint32_t age_s = (millis() - r->ts_ms) / 1000u;
	p = put_s(ft, "RSSI ");
	if (r->rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-r->rssi_dbm), 1, ' '); }
	else p = put_u(p, (uint32_t)r->rssi_dbm, 1, ' ');
	if (ism_st.rssi_peak_valid) {
		p = put_s(p, " PK ");
		if (ism_st.rssi_peak_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-ism_st.rssi_peak_dbm), 1, ' '); }
		else p = put_u(p, (uint32_t)ism_st.rssi_peak_dbm, 1, ' ');
	}
	p = put_s(p, " ");
	p = put_u(p, age_s, 1, ' ');
	p = put_s(p, "s [");
	p = put_u(p, (uint32_t)(ism_hist_sel + 1), 1, ' ');
	*p++ = '/';
	p = put_u(p, ism_st.hist_n, 1, ' ');
	*p++ = ']'; *p = 0;

	gfx_item_t it[6] = {
		{ &f_small, (int16_t)(CARD_X + 10), 138, C_TEXT, r->model },
		{ &f_tiny, (int16_t)(CARD_X + CARD_W - 32 - gfx_text_w(&f_tiny, bl) / 2), 139, C_WHITE, bl },
		{ &f_tiny, (int16_t)(CARD_X + 10), 160, C_DIM, idt },
		{ &f_big, (int16_t)(CARD_X + 10), 180, C_WHITE, valt },
		{ &f_tiny, (int16_t)(CARD_X + 10), 218, C_DIM, rawt },
		{ &f_tiny, (int16_t)(CARD_X + 10), 240, C_DIM, ft },
	};

	for (int dy = 0; dy < 138; dy++) {
		int e = dy < 14 ? dy : (137 - dy < 14 ? 137 - dy : 14);
		gfx_round_row(row, CARD_W, 14, e, C_CARD, C_BG);
		if (dy >= 7 && dy < 23) {
			int py = dy - 7;
			int pe = py < 5 ? py : (15 - py < 5 ? 15 - py : 5);
			gfx_round_row_over(row + (CARD_W - 56), 48, 5, pe, cc);
		}
		gfx_text_row(row, CARD_X, 130 + dy, CARD_W, it, 6);
		gfx_row(CARD_X, 130 + dy, row, CARD_W);
	}
}

static void ism_draw_list_row(int slot, const char *left, const char *right, color_t rcol, const font_t *rf, int ry_off, int sel)
{
	const int x0 = CARD_X + 6;
	const int y0 = 57 + slot * 25;
	const int w = CARD_W - 12;
	const int h = 22;

	gfx_item_t it[2] = {
		{ &f_small, (int16_t)(CARD_X + 12), (int16_t)(y0 + 2), SEL_TX(C_TEXT, sel), left },
		{ rf, (int16_t)(CARD_X + CARD_W - 12 - gfx_text_w(rf, right)), (int16_t)(y0 + ry_off), SEL_TX(rcol, sel), right },
	};

	color_t row[CARD_W - 12];
	for (int dy = 0; dy < h; dy++) {
		for (int x = 0; x < w; x++) row[x] = C_CARD;
		if (sel) {
			int e = dy < 6 ? dy : (h - 1 - dy < 6 ? h - 1 - dy : 6);
			gfx_round_row_over(row, w, 6, e, C_SELBG);
		}
		gfx_text_row(row, x0, y0 + dy, w, it, 2);
		gfx_row(x0, y0 + dy, row, w);
	}
}

static void ism_draw_chsel_slot(int slot, int idx)
{
	char t[32], *p = put_u(t, (uint32_t)(idx + 1), 1, ' ');
	p = put_s(p, ". ");
	put_s(p, ism_channels[idx].name);
#if defined(__csky__)
	const char *m = ism_channels[idx].mod_type == ISM_MOD_2FSK ? "2FSK*" :
	                ism_channels[idx].mod_type == ISM_MOD_ASK ? "ASK" : "OOK";
	color_t mc = ism_channels[idx].mod_type == ISM_MOD_2FSK ? C_DIM : C_CYAN;
#else
	const char *m = ism_channels[idx].mod_type == ISM_MOD_2FSK ? "2FSK" :
	                ism_channels[idx].mod_type == ISM_MOD_ASK ? "ASK" : "OOK";
	color_t mc = C_CYAN;
#endif
	ism_draw_list_row(slot, t, m, mc, &f_tiny, 5, idx == ism_st.ch_idx);
}

static void ism_draw_chsel(int full)
{
	if (full) {
		app_title("ISM433 Channels");
		gfx_round(CARD_X, 52, CARD_W, 218, 14, C_CARD, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 284, "Up/Dn:Select  OK:Monitor  Back", C_DIM, C_BG);
		ism_chsel_last = -1;
		ism_chsel_top = -1;
	}
	int top = ism_st.ch_idx > 4 ? ism_st.ch_idx - 4 : 0;
	if (full || top != ism_chsel_top) {
		for (int row = 0; row < 8 && top + row < ism_chan_count; row++) {
			ism_draw_chsel_slot(row, top + row);
		}
	} else if (ism_chsel_last != ism_st.ch_idx) {
		int old_s = ism_chsel_last - top;
		int new_s = ism_st.ch_idx - top;
		if (old_s >= 0 && old_s < 8 && ism_chsel_last >= 0 && ism_chsel_last < ism_chan_count)
			ism_draw_chsel_slot(old_s, ism_chsel_last);
		if (new_s >= 0 && new_s < 8)
			ism_draw_chsel_slot(new_s, ism_st.ch_idx);
	}
	ism_chsel_last = ism_st.ch_idx;
	ism_chsel_top = top;
}

static void ism_draw_cfg_slot(int slot, int i)
{
	static const char *const names[14] = {
		"Nexus", "Oregon v2.1", "Acurite 606TX", "Acurite 592TXR",
		"LaCrosse TX141", "EV1527 Remote", "2-FSK NB", "Prologue",
		"Raw Fallback", "Temp Unit", "Capture", "OOK Threshold", "Freq Trim Hz", "433 Scan"
	};
	char val[16];
	if (i < 8) {
		int on = (ism_cfg.dec_mask >> i) & 1u;
		put_s(val, on ? "ON" : "OFF");
	} else if (i == 8) {
		put_s(val, ism_cfg.raw_fallback ? "ON" : "OFF");
	} else if (i == 9) {
		put_s(val, ism_cfg.temp_f ? "F" : "C");
	} else if (i == 10) {
		put_s(val, ism_cfg.fast_cap_en == 0 ? "Tap 24k" : ism_cfg.fast_cap_en == 1 ? "Timer3" : "Dual");
	} else if (i == 11) {
		put_s(val, ism_cfg.ook_thr_mode ? "Fixed" : "Auto");
	} else if (i == 12) {
		char *p = val;
		int32_t tr = ism_cfg.freq_trim_hz;
		if (tr < 0) { *p++ = '-'; tr = -tr; }
		put_u(p, (uint32_t)tr, 1, ' ');
	} else {
		put_s(val, ism_cfg.scan_433 == 0 ? "Off" : ism_cfg.scan_433 == 1 ? "920+945" : "895..955");
	}
	ism_draw_list_row(slot, names[i], val, C_CYAN, &f_small, 2, i == ism_cfg_row);
}

static void ism_draw_cfg(int full)
{
	if (full) {
		app_title("ISM433 Config");
		gfx_round(CARD_X, 52, CARD_W, 218, 14, C_CARD, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 284, "OK:Toggle  Up/Dn:Row  Back:Mon", C_DIM, C_BG);
		ism_cfg_last = -1;
		ism_cfg_top = -1;
	}
	int top = ism_cfg_row > 5 ? ism_cfg_row - 5 : 0;
	if (full || top != ism_cfg_top) {
		for (int row = 0; row < 8 && top + row < 14; row++) {
			ism_draw_cfg_slot(row, top + row);
		}
	} else if (ism_cfg_row != ism_cfg_last) {
		int old_s = ism_cfg_last - top;
		int new_s = ism_cfg_row - top;
		if (old_s >= 0 && old_s < 8 && ism_cfg_last >= 0 && ism_cfg_last < 14)
			ism_draw_cfg_slot(old_s, ism_cfg_last);
		if (new_s >= 0 && new_s < 8)
			ism_draw_cfg_slot(new_s, ism_cfg_row);
	} else {
		int cur_s = ism_cfg_row - top;
		if (cur_s >= 0 && cur_s < 8)
			ism_draw_cfg_slot(cur_s, ism_cfg_row);
	}
	ism_cfg_last = ism_cfg_row;
	ism_cfg_top = top;
}

static color_t ism_proto_color(ism_dec_id_t d)
{
	switch (d) {
	case ISM_DEC_NEXUS:
	case ISM_DEC_PROLOGUE:       return C_ORANGE;
	case ISM_DEC_OREGON_V21:     return C_CYAN;
	case ISM_DEC_ACURITE_606TX:
	case ISM_DEC_ACURITE_592TXR: return C_GREEN;
	case ISM_DEC_LACROSSE_TX141: return C_TEAL;
	case ISM_DEC_EV1527:         return C_PURPLE;
	case ISM_DEC_FSK_NB:         return C_BLUE;
	default:                     return C_YELLOW;
	}
}

static void ism_fmt_time(char *dst, const ism_result_t *r)
{
	char *p = dst;
	if (r->ts_valid) {
		p = put_u(p, r->ts_h, 2, '0'); *p++ = ':';
		p = put_u(p, r->ts_m, 2, '0'); *p++ = ':';
		put_u(p, r->ts_s, 2, '0');
	} else {
		uint32_t age = (millis() - r->ts_ms) / 1000u;
		if (age >= 60u) {
			p = put_u(p, age / 60u, 1, ' '); *p++ = 'm';
			p = put_u(p, age % 60u, 2, '0'); *p++ = 's'; *p = 0;
		} else {
			p = put_u(p, age, 1, ' '); *p++ = 's'; *p = 0;
		}
	}
}

static void ism_hist_clamp(void)
{
	if (ism_st.hist_n == 0) { ism_hist_cur = 0; ism_hist_top = 0; return; }
	if (ism_hist_cur < 0) ism_hist_cur = 0;
	if (ism_hist_cur >= ism_st.hist_n) ism_hist_cur = ism_st.hist_n - 1;
	if (ism_hist_cur < ism_hist_top) ism_hist_top = ism_hist_cur;
	if (ism_hist_cur >= ism_hist_top + ISM_HIST_VIS) ism_hist_top = ism_hist_cur - ISM_HIST_VIS + 1;
	int max_top = ism_st.hist_n > ISM_HIST_VIS ? ism_st.hist_n - ISM_HIST_VIS : 0;
	if (ism_hist_top > max_top) ism_hist_top = max_top;
	if (ism_hist_top < 0) ism_hist_top = 0;
}

static void ism_draw_hist_card(int slot, int idx)
{
	const int ix = CARD_X + 5;
	const int iw = CARD_W - 14;
	const int iy = 52 + slot * 73;
	const int ih = 70;
	int sel = (idx == ism_hist_cur);
	const ism_result_t *r = &ism_st.hist[idx];
	color_t acc = ism_proto_color(r->dec_id);
	color_t body_bg = sel ? C_SELBG : C_BG;
	color_t hdr_bg = sel ? acc : C_GROUP;

	char hdr[16];
	strncpy(hdr, r->model[0] ? r->model : "RAW", sizeof(hdr) - 1);
	hdr[sizeof(hdr) - 1] = 0;
	char ts[16];
	ism_fmt_time(ts, r);

	char idt[48], *p = put_s(idt, "ID:0x");
	p = ism_put_hex_u32(p, r->id, r->id > 0xFFu ? 5 : 2);
	if (r->channel) { p = put_s(p, " Ch"); p = put_u(p, r->channel, 1, ' '); }
	if (r->battery_ok != ISM_BATT_NA) { p = put_s(p, r->battery_ok ? " BAT OK" : " BAT LO"); }

	char xct[10] = "";
	if (r->rx_count > 1u) { p = put_s(xct, "x"); put_u(p, r->rx_count, 1, ' '); }

	char valt[32];
	if (r->temp_c_x10 != ISM_TEMP_NA) {
		int16_t tv = ism_cfg.temp_f ? (int16_t)(r->temp_c_x10 * 9 / 5 + 320) : r->temp_c_x10;
		p = ism_put_s10(valt, tv);
		p = put_s(p, ism_cfg.temp_f ? "F" : "C");
		if (r->humidity != ISM_HUM_NA) {
			p = put_s(p, " ");
			p = put_u(p, r->humidity, 1, ' ');
			put_s(p, "%");
		}
	} else {
		put_s(valt, r->state[0] ? r->state : "RAW");
	}

	char rt[16];
	p = rt;
	if (r->rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-r->rssi_dbm), 1, ' '); }
	else p = put_u(p, (uint32_t)r->rssi_dbm, 1, ' ');
	put_s(p, "dBm");

	gfx_item_t it[7] = {
		{ &f_tiny, (int16_t)(ix + (sel ? 6 : 8)), (int16_t)(iy + 3), sel ? C_WHITE : acc, hdr },
		{ &f_tiny, (int16_t)(ix + iw - 5 - gfx_text_w(&f_tiny, ts)), (int16_t)(iy + 3), sel ? C_WHITE : C_DIM, ts },
		{ &f_tiny, (int16_t)(ix + 6), (int16_t)(iy + 23), SEL_TX(C_DIM, sel), idt },
		{ &f_tiny, (int16_t)(ix + iw - 5 - gfx_text_w(&f_tiny, xct)), (int16_t)(iy + 23), SEL_TX(C_TEXT, sel), xct },
		{ &f_small, (int16_t)(ix + 6), (int16_t)(iy + 43), SEL_TX(C_TEXT, sel), valt },
		{ &f_tiny, (int16_t)(ix + iw - 5 - gfx_text_w(&f_tiny, rt)), (int16_t)(iy + 46), SEL_TX(r->crc_ok ? C_GREEN : C_YELLOW, sel), rt },
		{ &f_tiny, 0, 0, 0, "" },
	};

	color_t row[CARD_W - 14];
	for (int dy = 0; dy < ih; dy++) {
		int e = dy < 8 ? dy : (ih - 1 - dy < 8 ? ih - 1 - dy : 8);
		if (sel) {
			gfx_round_row(row, iw, 8, e, acc, C_CARD);
			if (dy >= 1 && dy < ih - 1) {
				int ei = (dy - 1) < 7 ? (dy - 1) : (ih - 2 - dy < 7 ? ih - 2 - dy : 7);
				gfx_round_row_over(row + 1, iw - 2, 7, ei, body_bg);
			}
		} else {
			gfx_round_row(row, iw, 8, e, body_bg, C_CARD);
		}
		if (dy >= 1 && dy < 20) {
			int hy = dy - 1;
			int he = hy < 7 ? hy : 7;
			gfx_round_row_over(row + 1, iw - 2, 7, he, hdr_bg);
			if (!sel && dy >= 3 && dy < 18) {
				row[2] = acc; row[3] = acc; row[4] = acc;
			}
		} else if (dy == 40) {
			color_t sc = sel ? C_GROUP : C_SEP;
			for (int x = 6; x < iw - 6; x++) row[x] = sc;
		} else if (dy >= ih - 3 && dy < ih - 1) {
			for (int x = 6; x < iw - 6; x++) row[x] = acc;
		}
		gfx_text_row(row, ix, iy + dy, iw, it, 6);
		gfx_row(ix, iy + dy, row, iw);
	}
}

static void ism_draw_hist(int full)
{
	if (full) {
		if (!ui_app_repainting()) gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
		status_bar();
		gfx_text(&f_med, CARD_X + 6, 24, "ISM433 Hist", C_TEXT, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 282, "Up/Dn:Scroll  OK:View  *:Clr", C_DIM, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 297, "P1/P2:Page  Back", C_DIM, C_BG);
		gfx_round(CARD_X, 48, CARD_W, 226, 12, C_CARD, C_BG);
		ism_hist_last_n = 0;
	}

	{
		char cnt[10], *p = put_u(cnt, ism_st.hist_n, 1, ' ');
		put_s(p, "/10");
		color_t pc = ism_st.hist_n ? C_ORANGE : C_SEP;
		gfx_item_t ci = { &f_tiny, (int16_t)(SAFE_W - 26 - gfx_text_w(&f_tiny, cnt) / 2), 27, C_WHITE, cnt };
		gfx_text_round(SAFE_W - 48, 24, 44, 18, 6, pc, C_BG, &ci, 1);
	}

	if (ism_st.hist_n == 0) {
		const char *l1 = "No signals decoded";
		const char *l2 = "Last 10 decoded packets";
		const char *l3 = "will appear here";
		gfx_item_t ei[3] = {
			{ &f_small, (int16_t)(SAFE_W / 2 - gfx_text_w(&f_small, l1) / 2), 130, C_TEXT, l1 },
			{ &f_tiny, (int16_t)(SAFE_W / 2 - gfx_text_w(&f_tiny, l2) / 2), 156, C_DIM, l2 },
			{ &f_tiny, (int16_t)(SAFE_W / 2 - gfx_text_w(&f_tiny, l3) / 2), 174, C_DIM, l3 },
		};
		gfx_text_round(CARD_X, 48, CARD_W, 226, 12, C_CARD, C_BG, ei, 3);
		ism_hist_last_n = 0;
		return;
	}

	ism_hist_clamp();
	for (int slot = 0; slot < ISM_HIST_VIS && ism_hist_top + slot < ism_st.hist_n; slot++) {
		ism_draw_hist_card(slot, ism_hist_top + slot);
	}
	if (ism_st.hist_n < ism_hist_last_n && ism_st.hist_n < ISM_HIST_VIS) {
		for (int slot = ism_st.hist_n; slot < ISM_HIST_VIS; slot++) {
			gfx_fill(CARD_X + 5, 52 + slot * 73, CARD_W - 14, 70, C_CARD);
		}
	}
	ism_hist_last_n = ism_st.hist_n;

	if (ism_st.hist_n > ISM_HIST_VIS) {
		const int sb_x = CARD_X + CARD_W - 7;
		const int sb_y = 54;
		const int sb_h = 212;
		int th = (sb_h * ISM_HIST_VIS) / ism_st.hist_n;
		if (th < 20) th = 20;
		int ty = ((sb_h - th) * ism_hist_top) / (ism_st.hist_n - ISM_HIST_VIS);
		for (int dy = 0; dy < sb_h; dy++) {
			color_t sc = (dy >= ty && dy < ty + th) ? C_CYAN : C_SEP;
			color_t sr[3] = { sc, sc, sc };
			gfx_row(sb_x, sb_y + dy, sr, 3);
		}
	}
}

static void ism_ui_draw(int full)
{
	switch (ism_view) {
	case RV_CHSEL: ism_draw_chsel(full); break;
	case RV_MON:   ism_draw_mon(full); break;
	case RV_CFG:   ism_draw_cfg(full); break;
	case RV_HIST:  ism_draw_hist(full); break;
	}
}

void ism_ui_open(void)
{
	ism_chsel_last = -1;
	ism_chsel_top = -1;
	ism_cfg_last = -1;
	ism_cfg_top = -1;
	if (ism_st.active) { ism_ui_draw(1); return; }
	ism_entry[0] = 0;
	ism_view = RV_MON;
	ism_hist_cur = 0;
	ism_hist_top = 0;
	ism_hist_last_n = 0;
	ism_last_seq = ism_st.hist_seq;
	ism_last_rssi = -999;
	ism_last_pkts = ism_st.rx_packets;
	ism433_enter(ism_st.ch_idx);
	ism_ui_draw(1);
}

void ism_ui_leave(void)
{
	ism_entry[0] = 0;
	ism433_leave();
}

int ism_ui_back(void)
{
	if (ism_entry[0]) {
		int n = (int)strlen(ism_entry);
		ism_entry[n - 1] = 0;
		ism_draw_rf_banner();
		return 1;
	}
	if (ism_view == RV_CFG) { ism_view = RV_MON; ism_ui_draw(1); return 1; }
	if (ism_view == RV_CHSEL) { ism_view = RV_MON; ism_ui_draw(1); return 1; }
	if (ism_view == RV_HIST) { ism_view = RV_MON; ism_ui_draw(1); return 1; }
	return 0;
}

static void ism_entry_commit(void)
{
	uint32_t hz = ui_parse_mhz(ism_entry);
	ism_entry[0] = 0;
	if (hz >= 16000000u && hz <= rf_rx_max()) ism433_set_freq(hz);
	else toast("Out of radio range");
	ism_draw_rf_banner();
	ism_draw_rssi_bar();
}

void ism_ui_key(int k)
{
	if (ism_view == RV_CHSEL) {
		if (k == K_UP || k == K_DOWN) {
			int n = ism_st.ch_idx + (k == K_UP ? -1 : 1);
			if (n < 0) n = ism_chan_count - 1;
			if (n >= ism_chan_count) n = 0;
			ism433_select_channel(n);
			ism_draw_chsel(0);
		} else if (k == K_OK) {
			ism_view = RV_MON;
			ism_ui_draw(1);
		}
		return;
	}
	if (ism_view == RV_MON) {
		if (ism_entry[0]) {
			int n = (int)strlen(ism_entry);
			if (k >= K_0 && k <= K_9 && n < 10) {
				ism_entry[n] = (char)('0' + k - K_0);
				ism_entry[n + 1] = 0;
				ism_draw_rf_banner();
			} else if (k == K_STAR && n < 10) {
				int dot = 0;
				for (int i = 0; i < n; i++) if (ism_entry[i] == '.') dot = 1;
				if (!dot) { ism_entry[n] = '.'; ism_entry[n + 1] = 0; ism_draw_rf_banner(); }
			} else if (k == K_OK || k == K_HASH) {
				ism_entry_commit();
			}
			return;
		}
		if (k == K_UP || k == K_DOWN) {
			int n = ism_st.ch_idx + (k == K_UP ? -1 : 1);
			if (n < 0) n = ism_chan_count - 1;
			if (n >= ism_chan_count) n = 0;
			ism433_select_channel(n);
			ism_draw_rf_banner();
			ism_draw_rssi_bar();
		} else if (k == K_P1 || k == K_P2) {
			ism_hist_cur = ism_hist_sel;
			ism_hist_clamp();
			ism_view = RV_HIST;
			ism_ui_draw(1);
		} else if (k >= K_0 && k <= K_9) {
			ism_entry[0] = (char)('0' + k - K_0);
			ism_entry[1] = 0;
			ism_draw_rf_banner();
		} else if (k == K_STAR) {
			ism433_clear_history();
			ism_hist_sel = 0;
			ism_ui_draw(0);
			toast("History cleared");
		} else if (k == K_HASH) {
			ism_view = RV_CHSEL;
			ism_ui_draw(1);
		} else if (k == K_OK) {
			ism_view = RV_CFG;
			ism_ui_draw(1);
		}
		return;
	}
	if (ism_view == RV_CFG) {
		if (k == K_UP || k == K_DOWN) {
			ism_cfg_row = (ism_cfg_row + (k == K_UP ? 13 : 1)) % 14;
			ism_draw_cfg(0);
		} else if (k == K_OK || k == K_P1 || k == K_P2) {
			if (ism_cfg_row < 8) ism_cfg.dec_mask ^= (uint8_t)(1u << ism_cfg_row);
			else if (ism_cfg_row == 8) ism_cfg.raw_fallback ^= 1u;
			else if (ism_cfg_row == 9) ism_cfg.temp_f ^= 1u;
			else if (ism_cfg_row == 10) {
				ism_cfg.fast_cap_en = (uint8_t)((ism_cfg.fast_cap_en + 1u) % 3u);
				ism433_set_freq(ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ism_st.ch_idx].freq_hz);
			}
			else if (ism_cfg_row == 11) ism_cfg.ook_thr_mode ^= 1u;
			else if (ism_cfg_row == 12) {
				int32_t step = (k == K_P1) ? -5000 : (k == K_P2) ? 5000 : 1000;
				int32_t nt = ism_cfg.freq_trim_hz + step;
				if (nt > 100000) nt = -100000;
				if (nt < -100000) nt = 100000;
				ism_cfg.freq_trim_hz = nt;
				ism433_set_freq(ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ism_st.ch_idx].freq_hz);
			} else if (ism_cfg_row == 13) {
				ism_cfg.scan_433 = (uint8_t)((ism_cfg.scan_433 + 1u) % 3u);
			}
			ism_draw_cfg(0);
		}
		return;
	}
	if (ism_view == RV_HIST) {
		if (k == K_UP || k == K_DOWN) {
			if (ism_st.hist_n > 1) {
				ism_hist_cur = (ism_hist_cur + (k == K_UP ? ism_st.hist_n - 1 : 1)) % ism_st.hist_n;
				ism_hist_clamp();
				ism_draw_hist(0);
			}
		} else if (k == K_P1 || k == K_P2) {
			if (ism_st.hist_n > 1) {
				ism_hist_cur += (k == K_P2) ? ISM_HIST_VIS : -ISM_HIST_VIS;
				ism_hist_clamp();
				ism_draw_hist(0);
			}
		} else if (k == K_OK) {
			if (ism_st.hist_n > 0) {
				ism_hist_sel = ism_hist_cur;
				ism_view = RV_MON;
				ism_ui_draw(1);
			}
		} else if (k == K_STAR) {
			ism433_clear_history();
			ism_hist_sel = 0;
			ism_hist_cur = 0;
			ism_hist_top = 0;
			ism_draw_hist(0);
			toast("History cleared");
		}
	}
}

void ism_ui_tick(uint32_t ms)
{
	static uint32_t age_ms;
	ism433_tick(ms);
	if (ism_st.hist_seq != ism_last_seq) {
		if (ism_st.hist_n > 0 && !ism_st.hist[0].ts_valid) {
			ui_stamp_hms(&ism_st.hist[0].ts_h, &ism_st.hist[0].ts_m, &ism_st.hist[0].ts_s, &ism_st.hist[0].ts_valid);
		}
		ism_last_seq = ism_st.hist_seq;
		age_ms = 0;
		if (ism_view == RV_MON) {
			ism_hist_sel = 0;
			ism_last_rssi = ism_st.rssi_dbm;
			ism_last_pkts = ism_st.rx_packets;
			ism_ui_draw(0);
		} else if (ism_view == RV_HIST) {
			ism_hist_clamp();
			ism_draw_hist(0);
		}
		return;
	}
	if (ism_view == RV_MON) {
		if (ism_st.hist_n && (age_ms += ms) >= 1000u) {
			age_ms = 0;
			ism_last_rssi = ism_st.rssi_dbm;
			ism_last_pkts = ism_st.rx_packets;
			ism_ui_draw(0);
		} else if (ism_st.rssi_dbm != ism_last_rssi || ism_st.rx_packets != ism_last_pkts) {
			ism_last_rssi = ism_st.rssi_dbm;
			ism_last_pkts = ism_st.rx_packets;
			ism_draw_rssi_bar();
		}
	} else if (ism_view == RV_HIST) {
		if (ism_st.hist_n && (age_ms += ms) >= 1000u) {
			age_ms = 0;
			int need_age = 0;
			for (int slot = 0; slot < ISM_HIST_VIS && ism_hist_top + slot < ism_st.hist_n; slot++) {
				if (!ism_st.hist[ism_hist_top + slot].ts_valid) { need_age = 1; break; }
			}
			if (need_age) ism_draw_hist(0);
		}
	}
}

void ism_ui_draw_full(void) { ism_ui_draw(1); }

void ism_ui_knob(int dir)
{
	if (ism_view == RV_MON && !ism_entry[0]) {
		uint32_t cur = ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ism_st.ch_idx].freq_hz;
		int32_t next = (int32_t)cur + (dir > 0 ? 5000 : -5000);
		if (next >= 16000000 && (uint32_t)next <= rf_rx_max()) {
			ism433_set_freq((uint32_t)next);
			ism_draw_rf_banner();
		}
		return;
	}
	ism_ui_key(dir > 0 ? K_UP : K_DOWN);
}
