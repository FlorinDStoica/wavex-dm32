// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: 433.92 MHz narrowband narrowband ISM UI (Channel Select -> RX Monitor -> TX Send/Replay -> Decoder Config).
// Included by src/ui.c.

enum { RV_CHSEL = 0, RV_MON = 1, RV_TX = 2, RV_CFG = 3, RV_HIST = 4 };
#define ISM_HIST_VIS 3
static uint8_t ism_view = RV_MON;
static int ism_hist_sel, ism_hist_cur, ism_hist_top, ism_tx_row, ism_cfg_row;
static uint8_t ism_last_seq, ism_last_tx;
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
	if (ism_st.tx_busy) {
		gfx_round(SAFE_W - 44, 24, 40, 18, 6, C_RED, C_BG);
		gfx_text_c(&f_tiny, SAFE_W - 24, 27, "TX", C_WHITE, C_RED);
	} else {
		gfx_round(SAFE_W - 44, 24, 40, 18, 6, C_GREEN, C_BG);
		gfx_text_c(&f_tiny, SAFE_W - 24, 27, "RX", C_WHITE, C_GREEN);
	}
}

static void ism_draw_rf_banner(void)
{
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	gfx_round(CARD_X, 48, CARD_W, 50, 12, C_CARD, C_BG);
	gfx_text(&f_small, CARD_X + 10, 53, ch->name, C_TEXT, C_CARD);

	char t[40], *p;
	uint32_t base_hz = ism_st.freq_hz ? ism_st.freq_hz : ch->freq_hz;
	uint32_t f_hz = (uint32_t)((int32_t)base_hz + (int32_t)ism_cfg.freq_trim_hz);
	if (ism_entry[0]) {
		p = put_s(t, ism_entry);
		put_s(p, "_");
	} else {
		p = put_freq(t, f_hz, 4);
		put_s(p, " MHz");
	}
	gfx_text(&f_small, CARD_X + 10, 74, t, C_CYAN, C_CARD);

	const char *ms = ch->mod_type == ISM_MOD_OOK ? "OOK" : ch->mod_type == ISM_MOD_ASK ? "ASK" : "2FSK";
	gfx_round(CARD_X + CARD_W - 76, 73, 38, 17, 5, C_ORANGE, C_CARD);
	gfx_text_c(&f_tiny, CARD_X + CARD_W - 57, 75, ms, C_WHITE, C_ORANGE);

	gfx_round(CARD_X + CARD_W - 34, 73, 28, 17, 5, C_BLUE, C_CARD);
	gfx_text_c(&f_tiny, CARD_X + CARD_W - 20, 75, "25k", C_WHITE, C_BLUE);
}

static void ism_draw_rssi_bar(void)
{
	gfx_fill(CARD_X, 102, CARD_W, 24, C_BG);
	char t[32], *p = t;
	if (ism_st.rssi_dbm <= -150) put_s(p, "--dBm");
	else {
		if (ism_st.rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-ism_st.rssi_dbm), 1, ' '); }
		else p = put_u(p, (uint32_t)ism_st.rssi_dbm, 1, ' ');
		put_s(p, "dBm");
	}
	gfx_text(&f_tiny, CARD_X + 4, 107, t, C_TEXT, C_BG);

	// 10-segment signal bar (x = 74..122, clear of -128dBm)
	int bars = (ism_st.rssi_dbm + 125) / 6;
	if (bars < 0) bars = 0;
	if (bars > 10) bars = 10;
	for (int i = 0; i < 10; i++) {
		color_t c = i < bars ? (i >= 7 ? C_ORANGE : C_GREEN) : C_SEP;
		gfx_fill(CARD_X + 70 + i * 5, 109, 3, 9, c);
	}

	p = put_s(t, "P:"); p = put_u(p, ism_st.rx_packets, 1, ' ');
	p = put_s(p, " OK:"); put_u(p, ism_st.rx_decoded, 1, ' ');
	gfx_text_r(&f_tiny, CARD_X + CARD_W - 4, 107, t, C_DIM, C_BG);
}

static void ism_draw_mon(int full)
{
	if (full) {
		gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
		status_bar();
		gfx_text(&f_med, CARD_X + 6, 24, "ISM433", C_TEXT, C_BG);
		ism_draw_header_pill();
		ism_draw_rf_banner();
	}
	ism_draw_rssi_bar();
	gfx_round(CARD_X, 130, CARD_W, 138, 14, C_CARD, C_BG);

	if (ism_st.hist_n == 0) {
		gfx_text_c(&f_small, SAFE_W / 2, 180, "Listening...", C_DIM, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 204, "Up/Dn: Ch  0-9:Freq  OK:Menu", C_DIM, C_CARD);
	} else {
		if (ism_hist_sel >= ism_st.hist_n) ism_hist_sel = 0;
		const ism_result_t *r = &ism_st.hist[ism_hist_sel];
		gfx_text(&f_small, CARD_X + 10, 138, r->model, C_TEXT, C_CARD);

		color_t cc = r->crc_ok ? C_GREEN : C_YELLOW;
		gfx_round(CARD_X + CARD_W - 56, 137, 48, 16, 5, cc, C_CARD);
		gfx_text_c(&f_tiny, CARD_X + CARD_W - 32, 139, r->crc_ok ? "CRC OK" : "RAW", C_WHITE, cc);

		char t[48], *p = put_s(t, "ID: 0x");
		p = ism_put_hex_u32(p, r->id, r->id > 0xFFu ? 5 : 2);
		if (r->channel) { p = put_s(p, "  CH "); p = put_u(p, r->channel, 1, ' '); }
		if (r->battery_ok != ISM_BATT_NA) { p = put_s(p, r->battery_ok ? "  BAT OK" : "  BAT LO"); }
		if (r->rx_count > 1u) { p = put_s(p, " x"); p = put_u(p, r->rx_count, 1, ' '); }
		gfx_text(&f_tiny, CARD_X + 10, 160, t, C_DIM, C_CARD);

		if (r->temp_c_x10 != ISM_TEMP_NA) {
			int16_t tv = ism_cfg.temp_f ? (int16_t)(r->temp_c_x10 * 9 / 5 + 320) : r->temp_c_x10;
			p = ism_put_s10(t, tv);
			p = put_s(p, ism_cfg.temp_f ? " F" : " C");
			if (r->humidity != ISM_HUM_NA) {
				p = put_s(p, "   ");
				p = put_u(p, r->humidity, 1, ' ');
				put_s(p, " %");
			}
			gfx_text(&f_big, CARD_X + 10, 180, t, C_WHITE, C_CARD);
		} else {
			gfx_text(&f_big, CARD_X + 10, 180, r->state[0] ? r->state : "OK", C_WHITE, C_CARD);
		}

		p = put_s(t, "RAW ");
		uint8_t nb = (uint8_t)((r->raw_bits + 7u) >> 3);
		if (nb > 7) nb = 7;
		for (uint8_t i = 0; i < nb; i++) {
			p = ism_put_hex_u32(p, r->raw[i], 2);
			if (i + 1 < nb) *p++ = ' ';
		}
		*p = 0;
		gfx_text(&f_tiny, CARD_X + 10, 218, t, C_DIM, C_CARD);

		uint32_t age_s = (millis() - r->ts_ms) / 1000u;
		p = put_s(t, "RSSI ");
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
		gfx_text(&f_tiny, CARD_X + 10, 240, t, C_DIM, C_CARD);
	}
	gfx_text_c(&f_tiny, SAFE_W / 2, 282, "OK:TX/Menu  Up/Dn:Ch  PTT:Hold TX", C_DIM, C_BG);
	gfx_text_c(&f_tiny, SAFE_W / 2, 297, "P1/P2:Hist  *:Clr  #:Chans  Back", C_DIM, C_BG);
}

static void ism_draw_chsel(void)
{
	app_title("ISM433 Channels");
	gfx_round(CARD_X, 52, CARD_W, 218, 14, C_CARD, C_BG);
	int top = ism_st.ch_idx > 4 ? ism_st.ch_idx - 4 : 0;
	for (int row = 0; row < 8 && top + row < ism_chan_count; row++) {
		int idx = top + row;
		int y = 59 + row * 25;
		int sel = (idx == ism_st.ch_idx);
		if (sel) gfx_round(CARD_X + 6, y - 2, CARD_W - 12, 22, 6, C_SELBG, C_CARD);
		char t[32], *p = put_u(t, (uint32_t)(idx + 1), 1, ' ');
		p = put_s(p, ". ");
		put_s(p, ism_channels[idx].name);
		gfx_text(&f_small, CARD_X + 12, y, t, SEL_TX(C_TEXT, sel), sel ? C_SELBG : C_CARD);
		const char *m = ism_channels[idx].mod_type == ISM_MOD_2FSK ? "2FSK" :
		                ism_channels[idx].mod_type == ISM_MOD_ASK ? "ASK" : "OOK";
		gfx_text_r(&f_tiny, CARD_X + CARD_W - 12, y + 3, m, SEL_TX(C_CYAN, sel), sel ? C_SELBG : C_CARD);
	}
	gfx_text_c(&f_tiny, SAFE_W / 2, 284, "Up/Dn:Select  OK:Monitor  Back", C_DIM, C_BG);
}

static void ism_draw_tx(void)
{
	gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
	status_bar();
	gfx_text(&f_med, CARD_X + 6, 24, "ISM433 TX", C_TEXT, C_BG);
	ism_draw_header_pill();
	ism_draw_rf_banner();
	gfx_round(CARD_X, 106, CARD_W, 162, 14, C_CARD, C_BG);

	const char *labels[5] = {
		"Send Channel Template",
		"Replay Last Decoded",
		"Power",
		"Repeats",
		"Decoder Config >",
	};
	for (int i = 0; i < 5; i++) {
		int y = 116 + i * 29;
		int sel = (i == ism_tx_row);
		if (sel) gfx_round(CARD_X + 6, y - 3, CARD_W - 12, 24, 6, C_SELBG, C_CARD);
		gfx_text(&f_small, CARD_X + 12, y, labels[i], SEL_TX(C_TEXT, sel), sel ? C_SELBG : C_CARD);
		if (i == 2) {
			gfx_text_r(&f_small, CARD_X + CARD_W - 12, y, ism_cfg.tx_power < 0 ? "Bench Min" : "Low (1W)",
			           SEL_TX(C_ORANGE, sel), sel ? C_SELBG : C_CARD);
		} else if (i == 3) {
			char t[8]; put_u(t, ism_cfg.tx_repeats, 1, ' ');
			gfx_text_r(&f_small, CARD_X + CARD_W - 12, y, t, SEL_TX(C_CYAN, sel), sel ? C_SELBG : C_CARD);
		}
	}
	gfx_text_c(&f_tiny, SAFE_W / 2, 284, "PTT:Hold to TX  Up/Dn:Row  Back", C_DIM, C_BG);
}

static void ism_draw_cfg(void)
{
	app_title("ISM433 Config");
	gfx_round(CARD_X, 52, CARD_W, 218, 14, C_CARD, C_BG);
	static const char *const names[13] = {
		"Nexus", "Oregon v2.1", "Acurite 606TX", "Acurite 592TXR",
		"LaCrosse TX141", "EV1527 Remote", "2-FSK NB", "Prologue",
		"Raw Fallback", "Temp Unit", "Fast Capture", "OOK Threshold", "Freq Trim Hz"
	};
	int top = ism_cfg_row > 5 ? ism_cfg_row - 5 : 0;
	for (int row = 0; row < 8 && top + row < 13; row++) {
		int i = top + row;
		int y = 59 + row * 25;
		int sel = (i == ism_cfg_row);
		if (sel) gfx_round(CARD_X + 6, y - 2, CARD_W - 12, 22, 6, C_SELBG, C_CARD);
		gfx_text(&f_small, CARD_X + 12, y, names[i], SEL_TX(C_TEXT, sel), sel ? C_SELBG : C_CARD);
		char val[16];
		if (i < 8) {
			int on = (ism_cfg.dec_mask >> i) & 1u;
			put_s(val, on ? "ON" : "OFF");
		} else if (i == 8) {
			put_s(val, ism_cfg.raw_fallback ? "ON" : "OFF");
		} else if (i == 9) {
			put_s(val, ism_cfg.temp_f ? "F" : "C");
		} else if (i == 10) {
			put_s(val, ism_cfg.fast_cap_en ? "Timer3" : "Tap 8k");
		} else if (i == 11) {
			put_s(val, ism_cfg.ook_thr_mode ? "Fixed" : "Auto");
		} else {
			char *p = val;
			int16_t tr = ism_cfg.freq_trim_hz;
			if (tr < 0) { *p++ = '-'; tr = (int16_t)(-tr); }
			put_u(p, (uint32_t)tr, 1, ' ');
		}
		gfx_text_r(&f_small, CARD_X + CARD_W - 12, y, val, SEL_TX(C_CYAN, sel), sel ? C_SELBG : C_CARD);
	}
	gfx_text_c(&f_tiny, SAFE_W / 2, 284, "OK:Toggle  Up/Dn:Row  Back:Mon", C_DIM, C_BG);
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

	if (sel) gfx_round_ring(ix, iy, iw, ih, 8, 1, acc, body_bg, C_CARD);
	else     gfx_round(ix, iy, iw, ih, 8, body_bg, C_CARD);

	char hdr[16];
	strncpy(hdr, r->model[0] ? r->model : "RAW", sizeof(hdr) - 1);
	hdr[sizeof(hdr) - 1] = 0;
	char ts[16];
	ism_fmt_time(ts, r);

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

	char t[48], *p = put_s(t, "ID:0x");
	p = ism_put_hex_u32(p, r->id, r->id > 0xFFu ? 5 : 2);
	if (r->channel) { p = put_s(p, " Ch"); p = put_u(p, r->channel, 1, ' '); }
	if (r->battery_ok != ISM_BATT_NA) { p = put_s(p, r->battery_ok ? " BAT OK" : " BAT LO"); }
	gfx_text(&f_tiny, ix + 6, iy + 23, t, SEL_TX(C_DIM, sel), body_bg);

	if (r->rx_count > 1u) {
		p = put_s(t, "x");
		put_u(p, r->rx_count, 1, ' ');
		gfx_text_r(&f_tiny, ix + iw - 5, iy + 23, t, SEL_TX(C_TEXT, sel), body_bg);
	}

	gfx_fill(ix + 6, iy + 40, iw - 12, 1, sel ? C_GROUP : C_SEP);

	if (r->temp_c_x10 != ISM_TEMP_NA) {
		int16_t tv = ism_cfg.temp_f ? (int16_t)(r->temp_c_x10 * 9 / 5 + 320) : r->temp_c_x10;
		p = ism_put_s10(t, tv);
		p = put_s(p, ism_cfg.temp_f ? "F" : "C");
		if (r->humidity != ISM_HUM_NA) {
			p = put_s(p, " ");
			p = put_u(p, r->humidity, 1, ' ');
			put_s(p, "%");
		}
		gfx_text(&f_small, ix + 6, iy + 43, t, SEL_TX(C_TEXT, sel), body_bg);
	} else {
		gfx_text(&f_small, ix + 6, iy + 43, r->state[0] ? r->state : "RAW", SEL_TX(C_TEXT, sel), body_bg);
	}

	p = t;
	if (r->rssi_dbm < 0) { *p++ = '-'; p = put_u(p, (uint32_t)(-r->rssi_dbm), 1, ' '); }
	else p = put_u(p, (uint32_t)r->rssi_dbm, 1, ' ');
	put_s(p, "dBm");
	gfx_text_r(&f_tiny, ix + iw - 5, iy + 46, t, SEL_TX(r->crc_ok ? C_GREEN : C_YELLOW, sel), body_bg);

	gfx_fill(ix + 6, iy + ih - 3, iw - 12, 2, acc);
}

static void ism_draw_hist(int full)
{
	if (full) {
		gfx_fill(0, 0, SAFE_W, SAFE_H, C_BG);
		status_bar();
		gfx_text(&f_med, CARD_X + 6, 24, "ISM433 Hist", C_TEXT, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 282, "Up/Dn:Scroll  OK:View  PTT:Replay", C_DIM, C_BG);
		gfx_text_c(&f_tiny, SAFE_W / 2, 297, "P1/P2:Page  *:Clr  Back", C_DIM, C_BG);
	}

	if (ism_st.tx_busy) {
		ism_draw_header_pill();
	} else {
		char cnt[10], *p = put_u(cnt, ism_st.hist_n, 1, ' ');
		put_s(p, "/10");
		color_t pc = ism_st.hist_n ? C_ORANGE : C_SEP;
		gfx_round(SAFE_W - 48, 24, 44, 18, 6, pc, C_BG);
		gfx_text_c(&f_tiny, SAFE_W - 26, 27, cnt, C_WHITE, pc);
	}

	gfx_round(CARD_X, 48, CARD_W, 226, 12, C_CARD, C_BG);
	if (ism_st.hist_n == 0) {
		gfx_text_c(&f_small, SAFE_W / 2, 130, "No signals decoded", C_TEXT, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 156, "Last 10 decoded packets", C_DIM, C_CARD);
		gfx_text_c(&f_tiny, SAFE_W / 2, 174, "will appear here", C_DIM, C_CARD);
		return;
	}

	ism_hist_clamp();
	for (int slot = 0; slot < ISM_HIST_VIS && ism_hist_top + slot < ism_st.hist_n; slot++) {
		ism_draw_hist_card(slot, ism_hist_top + slot);
	}

	if (ism_st.hist_n > ISM_HIST_VIS) {
		const int sb_x = CARD_X + CARD_W - 7;
		const int sb_y = 54;
		const int sb_h = 212;
		gfx_fill(sb_x, sb_y, 3, sb_h, C_SEP);
		int th = (sb_h * ISM_HIST_VIS) / ism_st.hist_n;
		if (th < 20) th = 20;
		int ty = sb_y + ((sb_h - th) * ism_hist_top) / (ism_st.hist_n - ISM_HIST_VIS);
		gfx_fill(sb_x, ty, 3, th, C_ORANGE);
	}
}

static void ism_ui_draw(int full)
{
	switch (ism_view) {
	case RV_CHSEL: ism_draw_chsel(); break;
	case RV_MON:   ism_draw_mon(full); break;
	case RV_TX:    ism_draw_tx(); break;
	case RV_CFG:   ism_draw_cfg(); break;
	case RV_HIST:  ism_draw_hist(full); break;
	}
}

static void ism_ui_open(void)
{
	if (ism_st.active) { ism_ui_draw(1); return; }
	ism_entry[0] = 0;
	ism_view = RV_MON;
	ism_hist_cur = 0;
	ism_hist_top = 0;
	ism_last_seq = ism_st.hist_seq;
	ism_last_tx = ism_st.tx_busy;
	ism_last_rssi = -999;
	ism_last_pkts = ism_st.rx_packets;
	ism433_enter(ism_st.ch_idx);
	ism_ui_draw(1);
}

static void ism_ui_leave(void)
{
	ism_entry[0] = 0;
	ism433_leave();
}

static int ism_ui_back(void)
{
	if (ism_st.tx_busy) { ism433_tx_abort(); ism_ui_draw(1); return 1; }
	if (ism_entry[0]) {
		int n = (int)strlen(ism_entry);
		ism_entry[n - 1] = 0;
		ism_draw_rf_banner();
		return 1;
	}
	if (ism_view == RV_CFG) { ism_view = RV_TX; ism_ui_draw(1); return 1; }
	if (ism_view == RV_TX)  { ism_view = RV_MON; ism_ui_draw(1); return 1; }
	if (ism_view == RV_CHSEL) { ism_view = RV_MON; ism_ui_draw(1); return 1; }
	if (ism_view == RV_HIST) { ism_view = RV_MON; ism_ui_draw(1); return 1; }
	return 0;
}

static void ism_do_tx(int replay)
{
	if (replay && ism_st.hist_n > 0 && ism_hist_sel < ism_st.hist_n && ism_st.hist[ism_hist_sel].dec_id == ISM_DEC_RAW) {
		toast("Cannot replay RAW");
		return;
	}
	int ok = replay ? ism433_tx_replay(ism_hist_sel) : ism433_tx_template();
	if (!ok) {
		uint32_t f_hz = ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ism_st.ch_idx].freq_hz;
		toast(replay && !ism_st.hist_n ? "No captured packet" : rf_tx_why(f_hz, 1));
		return;
	}
	ism_last_tx = ism_st.tx_busy;
	ism_ui_draw(1);
}

static void ism_ui_ptt(int down)
{
	if (!down) {
		if (ism_st.tx_busy) { ism433_tx_abort(); ism_last_tx = 0; ism_ui_draw(1); }
		return;
	}
	if (ism_st.tx_busy) return;
	if (ism_view == RV_HIST) {
		ism_hist_sel = ism_hist_cur;
		ism_do_tx(1);
		return;
	}
	ism_do_tx(ism_view == RV_TX && ism_tx_row == 1);
}

static void ism_entry_commit(void)
{
	uint32_t hz = ed_parse_mhz(ism_entry);
	ism_entry[0] = 0;
	if (hz >= 16000000u && hz <= rf_rx_max()) ism433_set_freq(hz);
	else toast("Out of radio range");
	ism_ui_draw(1);
}

static void ism_ui_key(int k)
{
	if (ism_view == RV_CHSEL) {
		if (k == K_UP || k == K_DOWN) {
			int n = ism_st.ch_idx + (k == K_UP ? -1 : 1);
			if (n < 0) n = ism_chan_count - 1;
			if (n >= ism_chan_count) n = 0;
			ism433_select_channel(n);
			ism_draw_chsel();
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
			ism_ui_draw(1);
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
			ism_view = RV_TX;
			ism_ui_draw(1);
		}
		return;
	}
	if (ism_view == RV_TX) {
		if (k == K_UP || k == K_DOWN) {
			ism_tx_row = (ism_tx_row + (k == K_UP ? 4 : 1)) % 5;
			ism_draw_tx();
		} else if (k == K_OK) {
			if (ism_tx_row == 0 || ism_tx_row == 1) toast("Hold PTT to TX");
			else if (ism_tx_row == 2) { ism_cfg.tx_power = (ism_cfg.tx_power < 0) ? 0 : -1; ism_draw_tx(); }
			else if (ism_tx_row == 3) { ism_cfg.tx_repeats = (uint8_t)((ism_cfg.tx_repeats % 10) + 1); ism_draw_tx(); }
			else if (ism_tx_row == 4) { ism_view = RV_CFG; ism_ui_draw(1); }
		}
		return;
	}
	if (ism_view == RV_CFG) {
		if (k == K_UP || k == K_DOWN) {
			ism_cfg_row = (ism_cfg_row + (k == K_UP ? 12 : 1)) % 13;
			ism_draw_cfg();
		} else if (k == K_OK || k == K_P1 || k == K_P2) {
			if (ism_cfg_row < 8) ism_cfg.dec_mask ^= (uint8_t)(1u << ism_cfg_row);
			else if (ism_cfg_row == 8) ism_cfg.raw_fallback ^= 1u;
			else if (ism_cfg_row == 9) ism_cfg.temp_f ^= 1u;
			else if (ism_cfg_row == 10) {
				ism_cfg.fast_cap_en ^= 1u;
				ism433_set_freq(ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ism_st.ch_idx].freq_hz);
			}
			else if (ism_cfg_row == 11) ism_cfg.ook_thr_mode ^= 1u;
			else if (ism_cfg_row == 12) {
				int step = (k == K_P1) ? -500 : 500;
				int32_t nt = ism_cfg.freq_trim_hz + step;
				if (nt > 5000) nt = -5000;
				if (nt < -5000) nt = 5000;
				ism_cfg.freq_trim_hz = (int16_t)nt;
				ism433_set_freq(ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ism_st.ch_idx].freq_hz);
			}
			ism_draw_cfg();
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

static void ism_ui_tick(uint32_t ms)
{
	static uint32_t age_ms;
	ism433_tick(ms);
	if (ism_st.tx_busy != ism_last_tx) {
		ism_last_tx = ism_st.tx_busy;
		ism_ui_draw(1);
		return;
	}
	if (ism_st.hist_seq != ism_last_seq) {
		if (ism_st.hist_n > 0 && !ism_st.hist[0].ts_valid) {
			ui_stamp_hms(&ism_st.hist[0].ts_h, &ism_st.hist[0].ts_m, &ism_st.hist[0].ts_s, &ism_st.hist[0].ts_valid);
		}
		ism_last_seq = ism_st.hist_seq;
		age_ms = 0;
		if (ism_view == RV_MON) {
			ism_hist_sel = 0;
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
