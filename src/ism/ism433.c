// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: narrowband 433.92 MHz narrowband ISM RX capture & Timer 3 TX modulator engine.
#include "ism433.h"
#include "ism433_bits.h"
#include "../dvmem.h"
#include "../board.h"
#include "../rf.h"
#include "../radio.h"
#include "../c7000.h"
#include "../mini.h"

// Fixed narrowband channel profile table (<= 25 kHz IF, 433.92 MHz ISM)
const ism_chan_t ism_channels[] = {
	{
		"OOK ALL", 433920000u, ISM_MOD_OOK, 0, 2000, ISM_DEC_ALL, 0,
		{ { 0x42, 0x80, 0xE1, 0xF3, 0x20 }, 36, 4, 10000 }
	},
	{
		"Nexus", 433920000u, ISM_MOD_OOK, 0, 1000, ISM_DEC_NEXUS, 0,
		{ { 0x42, 0x80, 0xE1, 0xF3, 0x20 }, 36, 4, 10000 }
	},
	{
		"Oregon v2.1", 433920000u, ISM_MOD_OOK, 0, 1024, ISM_DEC_OREGON_V21, 0,
		{ { 0x1D, 0x20, 0x10, 0xA4, 0x05, 0x22, 0x00, 0x50, 0x00 }, 72, 3, 12000 }
	},
	{
		"Acurite 606", 433920000u, ISM_MOD_OOK, 0, 2500, ISM_DEC_ACURITE_606TX, 0,
		{ { 0xA5, 0x80, 0xE1, 0x00 }, 32, 4, 10000 }
	},
	{
		"Acurite 592", 433920000u, ISM_MOD_OOK, 0, 2500, ISM_DEC_ACURITE_592TXR, 0,
		{ { 0x41, 0x23, 0x44, 0x32, 0x09, 0x49, 0x00 }, 56, 4, 10000 }
	},
	{
		"LaCrosse", 433920000u, ISM_MOD_OOK, 0, 2400, ISM_DEC_LACROSSE_TX141, 0,
		{ { 0x55, 0x02, 0xD5, 0x37, 0x00 }, 40, 4, 10000 }
	},
	{
		"EV1527", 433920000u, ISM_MOD_ASK, 0, 1500, ISM_DEC_EV1527, 0,
		{ { 0xA5, 0x5A, 0x01 }, 24, 5, 11000 }
	},
	{
		"Prologue", 433920000u, ISM_MOD_OOK, 0, 1000, ISM_DEC_PROLOGUE, 0,
		{ { 0x95, 0x28, 0x0E, 0x13, 0x20 }, 36, 4, 10000 }
	},
	{
		"2-FSK 4k8", 433920000u, ISM_MOD_2FSK, 5000, 4800, ISM_DEC_FSK_NB, 0,
		{ { 0x42, 0x80, 0xE1, 0x32 }, 32, 3, 12000 }
	},
	{
		"2-FSK 9k6", 433920000u, ISM_MOD_2FSK, 10000, 9600, ISM_DEC_FSK_NB, 0,
		{ { 0x42, 0x80, 0xE1, 0x32 }, 32, 3, 12000 }
	},
};
const int ism_chan_count = (int)(sizeof(ism_channels) / sizeof(ism_channels[0]));

ism_cfg_t ism_cfg = {
	.dec_mask     = 0xFFu,
	.tx_repeats   = 4,
	.tx_power     = -1,	// Bench Min (~100 mW) by default for safety
	.freq_trim_hz = 0,
	.fast_cap_en  = 0,
	.ook_thr_mode = 0,
	.temp_f       = 0,
	.raw_fallback = 1,
};

ism_state_t ism_st;

typedef struct {
	ism_pulse_data_t rx_buf[2];
	ism_bitbuf_t     bb;
	ism_sym_t        tx_syms[ISM_MAX_SYMS];
} ism_ws_t;

_Static_assert(sizeof(ism_ws_t) <= DVMEM_N, "ism_ws_t exceeds dvmem");
static inline ism_ws_t *ws_ptr(void) { return (ism_ws_t *)(void *)dvmem; }

// ---- RX Slicer State ----
static volatile uint8_t rx_pkt_ready, rx_cap_idx, rx_ready_idx;
static int32_t  s_pk, s_fl, s_dc;
static int32_t  s_prev;
static uint8_t  s_lvl;
static uint32_t s_samp_idx;
static uint32_t s_edge_samp, s_edge_frac;
static uint16_t s_cur_mark;
static uint32_t rssi_ms, tx_elapsed_ms;

// ---- Timer 3 Fast-Cap & TX State ----
static volatile uint8_t  tx_done_flag, t3_rx_on;
static volatile int      tx_idx, tx_n;
static volatile uint8_t  tx_rep_cur, tx_rep_tot, tx_is_fsk;
static volatile uint16_t tx_gap_us;

#if defined(__csky__)
#include "../hw.h"
#define T3(o)   REG(0x14000028u + (o))
#define IRQ_T3  3

static uint8_t  fc_lvl, fc_tick_div;
static uint32_t fc_edge_ticks;
static uint16_t fc_mark_us, fc_thr_raw, fc_pk_raw, fc_fl_raw;

static void t3_rx_isr(void)
{
	(void)T3(0x0C);
	if (!ism_st.active || ism_st.tx_busy || rf_transmitting() || dvmem_owner != DV_ISM433) return;
	ism_ws_t *ws = ws_ptr();
	ism_pulse_data_t *cap = &ws->rx_buf[rx_cap_idx];
	uint16_t raw = rf_ism_rssi_raw();
	uint32_t now_ticks = board_ticks();

	if (ism_cfg.ook_thr_mode == 1) {
		fc_thr_raw = 170;
	} else {
		if (raw > fc_pk_raw) fc_pk_raw = raw;
		else if (fc_pk_raw > fc_fl_raw + 10) fc_pk_raw--;
		if (raw < fc_fl_raw || !fc_fl_raw) fc_fl_raw = raw;
		else if (++fc_tick_div >= 16u) { fc_tick_div = 0; if (fc_fl_raw < fc_pk_raw) fc_fl_raw++; }
		uint16_t span = (uint16_t)(fc_pk_raw - fc_fl_raw);
		fc_thr_raw = (span > 16u) ? (uint16_t)(fc_fl_raw + span / 2u) : (uint16_t)(fc_fl_raw + 10u);
	}

	uint8_t n_lvl = (raw >= fc_thr_raw) ? 1u : 0u;
	uint32_t dur = (now_ticks - fc_edge_ticks) / 84u;
	if (n_lvl != fc_lvl) {
		if (dur > 65000u) dur = 65000u;
		if (fc_lvl == 1u) {
			fc_mark_us = (uint16_t)dur;
		} else if (fc_mark_us >= 50u && cap->num_pulses < ISM_MAX_PULSES) {
			uint16_t n = cap->num_pulses;
			cap->pulse[n] = fc_mark_us;
			cap->gap[n] = (uint16_t)dur;
			cap->num_pulses = (uint16_t)(n + 1);
			ism_st.rx_pulses++;
		}
		fc_lvl = n_lvl;
		fc_edge_ticks = now_ticks;
	} else if (fc_lvl == 0u && dur > 15000u && cap->num_pulses >= 12u && !rx_pkt_ready) {
		uint16_t n = cap->num_pulses;
		if (fc_mark_us >= 50u && n < ISM_MAX_PULSES) {
			cap->pulse[n] = fc_mark_us;
			cap->gap[n] = 15000u;
			cap->num_pulses = (uint16_t)(n + 1);
		}
		rx_ready_idx = rx_cap_idx;
		rx_cap_idx ^= 1u;
		ws->rx_buf[rx_cap_idx].num_pulses = 0;
		fc_mark_us = 0;
		WX_SYNC();
		rx_pkt_ready = 1;
	}
}

static void t3_rx_start(void)
{
	if (t3_rx_on || ism_st.tx_busy) return;
	fc_lvl = 0; fc_edge_ticks = board_ticks(); fc_tick_div = 0;
	fc_mark_us = 0; fc_pk_raw = 0; fc_fl_raw = 0;
	irq_set(IRQ_T3, t3_rx_isr);
	T3(0x08) = 0;
	T3(0x00) = 84u * 250u;	// 250 us poll
	T3(0x08) = 0x03;
	irq_enable(IRQ_T3, 1);
	t3_rx_on = 1;
}

static void t3_stop(void)
{
	irq_enable(IRQ_T3, 0);
	T3(0x08) = 0;
	(void)T3(0x0C);
	t3_rx_on = 0;
}

static void t3_tx_isr(void)
{
	(void)T3(0x0C);
	T3(0x08) = 0;
	ism_ws_t *ws = ws_ptr();
	int idx = tx_idx + 1;
	if (idx < tx_n) {
		tx_idx = idx;
		uint8_t lvl = ws->tx_syms[idx].level;
		uint16_t dur = ws->tx_syms[idx].duration_us;
		if (tx_is_fsk) rf_ism_tx_fsk(lvl);
		else           rf_ism_tx_ook(lvl);
		T3(0x00) = (uint32_t)(dur ? dur : 50u) * 84u;
		T3(0x08) = 0x03;
		return;
	}
	uint8_t rep = (uint8_t)(tx_rep_cur + 1);
	tx_rep_cur = rep;
	ism_st.tx_rep_cur = rep;
	if (rep < tx_rep_tot) {
		tx_idx = -1;
		if (!tx_is_fsk) rf_ism_tx_ook(0);
		T3(0x00) = (uint32_t)(tx_gap_us ? tx_gap_us : 10000u) * 84u;
		T3(0x08) = 0x03;
		return;
	}
	irq_enable(IRQ_T3, 0);
	if (!tx_is_fsk) rf_ism_tx_ook(0);
	WX_SYNC();
	tx_done_flag = 1;
}

static void t3_tx_arm(uint8_t lvl0, uint16_t dur0_us)
{
	t3_stop();
	if (tx_is_fsk) rf_ism_tx_fsk(lvl0);
	else           rf_ism_tx_ook(lvl0);
	irq_set(IRQ_T3, t3_tx_isr);
	T3(0x08) = 0;
	T3(0x00) = (uint32_t)(dur0_us ? dur0_us : 50u) * 84u;
	T3(0x08) = 0x03;
	irq_enable(IRQ_T3, 1);
}
#else
static void t3_rx_start(void) { t3_rx_on = 0; }
static void t3_stop(void) { t3_rx_on = 0; }
static void t3_tx_arm(uint8_t lvl0, uint16_t dur0_us)
{
	(void)lvl0; (void)dur0_us;
	// On simulator, stay in TX until PTT release aborts via ism433_tx_abort()
}
#endif

static void rx_reset_slicer(void)
{
	if (dvmem_owner == DV_ISM433) {
		ism_ws_t *ws = ws_ptr();
		ws->rx_buf[0].num_pulses = 0;
		ws->rx_buf[1].num_pulses = 0;
	}
	rx_cap_idx = 0;
	rx_ready_idx = 0;
	rx_pkt_ready = 0;
	s_pk = 0; s_fl = 0; s_dc = 0;
	s_prev = 0; s_lvl = 0;
	s_samp_idx = 0; s_edge_samp = 0; s_edge_frac = 0;
	s_cur_mark = 0;
}

static uint32_t chan_tuned_hz(int ch_idx)
{
	uint32_t base = ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ch_idx].freq_hz;
	int32_t f = (int32_t)base + (int32_t)ism_cfg.freq_trim_hz;
	return (uint32_t)f;
}

void ism433_select_channel(int ch_idx)
{
	if (ch_idx < 0) ch_idx = 0;
	if (ch_idx >= ism_chan_count) ch_idx = ism_chan_count - 1;
	if (ism_st.tx_busy) ism433_tx_abort();
	t3_stop();
	ism_st.ch_idx = (uint8_t)ch_idx;
	ism_st.freq_hz = ism_channels[ch_idx].freq_hz;
	ism_st.rx_pulses = 0;
	rx_reset_slicer();

	const ism_chan_t *ch = &ism_channels[ch_idx];
	int is_fsk = (ch->mod_type == ISM_MOD_2FSK);
	radio_ism433(1, chan_tuned_hz(ch_idx), is_fsk);
	if (!is_fsk && (ch->fast_cap || ism_cfg.fast_cap_en)) t3_rx_start();
}

void ism433_set_freq(uint32_t hz)
{
	if (hz < 16000000u || hz > rf_rx_max()) return;
	if (ism_st.tx_busy) ism433_tx_abort();
	t3_stop();
	ism_st.freq_hz = hz;
	ism_st.rx_pulses = 0;
	rx_reset_slicer();
	if (!ism_st.active) return;

	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	int is_fsk = (ch->mod_type == ISM_MOD_2FSK);
	radio_ism433(1, chan_tuned_hz(ism_st.ch_idx), is_fsk);
	if (!is_fsk && (ch->fast_cap || ism_cfg.fast_cap_en)) t3_rx_start();
}

void ism433_enter(int ch_idx)
{
	if (ch_idx < 0 || ch_idx >= ism_chan_count) ch_idx = ism_st.ch_idx;
	dvmem_owner = DV_ISM433;
	memset(dvmem, 0, sizeof(ism_ws_t));
	ism_st.active = 1;
	ism_st.tx_busy = 0;
	tx_done_flag = 0;
	tx_elapsed_ms = 0;
	ism433_select_channel(ch_idx);
}

void ism433_leave(void)
{
	if (!ism_st.active) return;
	ism433_tx_abort();
	t3_stop();
	ism_st.active = 0;
	radio_ism433(0, 0, 0);
	if (dvmem_owner == DV_ISM433) dvmem_owner = DV_NONE;
}

void ism433_rx_samples(const int16_t *pcm, int n)
{
	if (!ism_st.active || ism_st.tx_busy || t3_rx_on || dvmem_owner != DV_ISM433) return;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	int is_fsk = (ch->mod_type == ISM_MOD_2FSK);
	ism_ws_t *ws = ws_ptr();

	for (int i = 0; i < n; i++) {
		int32_t s = pcm[i];
		int32_t thr, hyst;
		if (is_fsk) {
			s_dc += (s - s_dc) >> 8;
			thr = s_dc;
			hyst = 200;
		} else if (ism_cfg.ook_thr_mode == 1) {
			thr = 1200;
			hyst = 200;
		} else {
			if (s_samp_idx == 0) { s_pk = s; s_fl = s; }
			if (s > s_pk) s_pk += (s - s_pk) >> 2;
			else          s_pk -= (s_pk - s) >> 9;
			if (s < s_fl) s_fl += (s - s_fl) >> 2;
			else          s_fl += (s - s_fl) >> 7;
			int32_t span = s_pk - s_fl;
			if (span < 600) span = 600;
			thr = s_fl + span / 2;
			hyst = span / 8;
		}

		uint8_t want = s_lvl;
		int32_t cross_thr = thr;
		if (!s_lvl && s > thr + hyst) { want = 1; cross_thr = thr + hyst; }
		else if (s_lvl && s < thr - hyst) { want = 0; cross_thr = thr - hyst; }

		if (want != s_lvl) {
			int32_t d = s - s_prev;
			int32_t frac_i = d ? ((cross_thr - s_prev) * 125 / d) : 62;
			if (frac_i < 0) frac_i = 0;
			if (frac_i > 125) frac_i = 125;
			uint32_t frac_us = (uint32_t)frac_i;
			int32_t dur_i = (int32_t)(s_samp_idx - s_edge_samp) * 125 + frac_i - (int32_t)s_edge_frac;
			if (dur_i < 0) dur_i = 0;
			if (dur_i > 65000) dur_i = 65000;
			uint32_t dur_us = (uint32_t)dur_i;

			if (s_lvl == 1u) {
				s_cur_mark = (uint16_t)dur_us;
			} else if (s_cur_mark >= 50u && ws->rx_buf[rx_cap_idx].num_pulses < ISM_MAX_PULSES) {
				ism_pulse_data_t *cap = &ws->rx_buf[rx_cap_idx];
				uint16_t idx = cap->num_pulses;
				cap->pulse[idx] = s_cur_mark;
				cap->gap[idx] = (uint16_t)dur_us;
				cap->num_pulses = (uint16_t)(idx + 1);
				ism_st.rx_pulses++;
				s_cur_mark = 0;
			}
			s_lvl = want;
			s_edge_samp = s_samp_idx;
			s_edge_frac = frac_us;
		} else if (s_lvl == 0u && !rx_pkt_ready) {
			uint32_t gap_us = (s_samp_idx - s_edge_samp) * 125u;
			ism_pulse_data_t *cap = &ws->rx_buf[rx_cap_idx];
			if (gap_us > 15000u && cap->num_pulses >= 12u) {
				uint16_t idx = cap->num_pulses;
				if (s_cur_mark >= 50u && idx < ISM_MAX_PULSES) {
					cap->pulse[idx] = s_cur_mark;
					cap->gap[idx] = 15000u;
					cap->num_pulses = (uint16_t)(idx + 1);
				}
				rx_ready_idx = rx_cap_idx;
				rx_cap_idx ^= 1u;
				ws->rx_buf[rx_cap_idx].num_pulses = 0;
				s_cur_mark = 0;
				WX_SYNC();
				rx_pkt_ready = 1;
			}
		}

		if (ws->rx_buf[rx_cap_idx].num_pulses >= ISM_MAX_PULSES && !rx_pkt_ready) {
			rx_ready_idx = rx_cap_idx;
			rx_cap_idx ^= 1u;
			ws->rx_buf[rx_cap_idx].num_pulses = 0;
			WX_SYNC();
			rx_pkt_ready = 1;
		}
		s_prev = s;
		s_samp_idx++;
	}
}

static int start_tx_syms(int n_syms, int is_fsk, uint16_t dev_hz, uint8_t repeats, uint16_t gap_us)
{
	if (!ism_st.active || ism_st.tx_busy || n_syms <= 0 || n_syms > ISM_MAX_SYMS) return 0;
	if (dvmem_owner != DV_ISM433) return 0;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	t3_stop();

	if (!rf_ism_tx_begin(chan_tuned_hz(ism_st.ch_idx), is_fsk, ism_cfg.tx_power, dev_hz)) {
		if (ch->mod_type != ISM_MOD_2FSK && (ch->fast_cap || ism_cfg.fast_cap_en)) t3_rx_start();
		return 0;
	}

	ism_ws_t *ws = ws_ptr();
	tx_idx = 0;
	tx_n = n_syms;
	tx_rep_cur = 0;
	tx_rep_tot = repeats ? repeats : 1;
	tx_gap_us = gap_us;
	tx_is_fsk = (uint8_t)is_fsk;
	tx_done_flag = 0;
	tx_elapsed_ms = 0;
	ism_st.tx_busy = 1;
	ism_st.tx_rep_cur = 0;
	ism_st.tx_rep_tot = tx_rep_tot;
	t3_tx_arm(ws->tx_syms[0].level, ws->tx_syms[0].duration_us);
	return 1;
}

int ism433_tx_template(void)
{
	if (!ism_st.active || ism_st.tx_busy || dvmem_owner != DV_ISM433) return 0;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	ism_ws_t *ws = ws_ptr();
	int is_fsk = (ch->mod_type == ISM_MOD_2FSK);
	int n = ism433_encode_frame(ch->decoder_id, ch->tx_tpl.bytes, ch->tx_tpl.bit_len, ch->baud_bps, ws->tx_syms, ISM_MAX_SYMS);
	uint8_t reps = ism_cfg.tx_repeats ? ism_cfg.tx_repeats : ch->tx_tpl.repeats;
	return start_tx_syms(n, is_fsk, ch->dev_hz, reps, ch->tx_tpl.gap_us);
}

int ism433_tx_replay(int hist_idx)
{
	if (!ism_st.active || ism_st.tx_busy || dvmem_owner != DV_ISM433) return 0;
	if (hist_idx < 0 || hist_idx >= ism_st.hist_n) return 0;
	const ism_result_t *r = &ism_st.hist[hist_idx];
	if (r->dec_id == ISM_DEC_RAW) return 0;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	ism_ws_t *ws = ws_ptr();
	int is_fsk = (r->dec_id == ISM_DEC_FSK_NB);
	uint16_t dev = is_fsk ? (ch->dev_hz ? ch->dev_hz : 5000u) : 0u;
	uint16_t baud = is_fsk ? (ch->baud_bps ? ch->baud_bps : 4800u) : ch->baud_bps;
	int n = ism433_encode_frame(r->dec_id, r->raw, r->raw_bits, baud, ws->tx_syms, ISM_MAX_SYMS);
	uint8_t reps = ism_cfg.tx_repeats ? ism_cfg.tx_repeats : ch->tx_tpl.repeats;
	return start_tx_syms(n, is_fsk, dev, reps, ch->tx_tpl.gap_us);
}

void ism433_clear_history(void)
{
	ism_st.hist_n = 0;
	memset(ism_st.hist, 0, sizeof(ism_st.hist));
	ism_st.rx_pulses = 0;
	ism_st.rx_packets = 0;
	ism_st.rx_decoded = 0;
	ism_st.rssi_peak_valid = 0;
	ism_st.hist_seq++;
}

void ism433_tx_abort(void)
{
	if (!ism_st.tx_busy) return;
	t3_stop();
	rf_ism_tx_end();
	ism_st.tx_busy = 0;
	tx_done_flag = 0;
	tx_elapsed_ms = 0;
	rx_reset_slicer();
	c7_audio_flush();
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	if (ch->mod_type != ISM_MOD_2FSK && (ch->fast_cap || ism_cfg.fast_cap_en)) t3_rx_start();
}

void ism433_tick(uint32_t ms)
{
	if (!ism_st.active || dvmem_owner != DV_ISM433) return;
	if (ism_st.tx_busy) {
		tx_elapsed_ms += ms;
		if (tx_elapsed_ms >= 15000u) ism433_tx_abort();
	}
	if (tx_done_flag) {
		tx_done_flag = 0;
		tx_elapsed_ms = 0;
		rf_ism_tx_end();
		ism_st.tx_busy = 0;
		rx_reset_slicer();
		c7_audio_flush();
		const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
		if (ch->mod_type != ISM_MOD_2FSK && (ch->fast_cap || ism_cfg.fast_cap_en)) t3_rx_start();
	}

	if (rx_pkt_ready) {
		WX_SYNC();
		ism_ws_t *ws = ws_ptr();
		const ism_pulse_data_t *pkt = &ws->rx_buf[rx_ready_idx];
		ism_st.rx_packets++;
		const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
		ism_result_t res;
		int ok = ism433_decode_pulses_bb(pkt, ch->decoder_id, ism_cfg.dec_mask, ch->baud_bps, ism_st.rssi_dbm, &ws->bb, &res);
		if (!ok && ism_cfg.raw_fallback && ch->decoder_id == ISM_DEC_ALL) {
			ok = ism433_decode_raw_pulses_bb(pkt, ism_st.rssi_dbm, &ws->bb, &res);
		}
		WX_SYNC();
		rx_pkt_ready = 0;
		if (ok) {
			uint32_t now = millis();
			res.ts_ms = now;
			res.freq_hz = chan_tuned_hz(ism_st.ch_idx);
			res.rx_count = 1;
			res.ts_valid = 0;
			if (ism_st.hist_n > 0 &&
			    ism_st.hist[0].dec_id == res.dec_id &&
			    ism_st.hist[0].id == res.id &&
			    ism_st.hist[0].raw_bits == res.raw_bits &&
			    memcmp(ism_st.hist[0].raw, res.raw, sizeof(res.raw)) == 0 &&
			    (now - ism_st.hist[0].ts_ms) <= 2000u) {
				ism_st.hist[0].ts_ms = now;
				ism_st.hist[0].rssi_dbm = res.rssi_dbm;
				ism_st.hist[0].freq_hz = res.freq_hz;
				ism_st.hist[0].ts_valid = 0;
				if (ism_st.hist[0].rx_count < 999u) ism_st.hist[0].rx_count++;
			} else {
				for (int i = ISM_HIST_N - 1; i > 0; i--) ism_st.hist[i] = ism_st.hist[i - 1];
				ism_st.hist[0] = res;
				if (ism_st.hist_n < ISM_HIST_N) ism_st.hist_n++;
			}
			ism_st.rx_decoded++;
			ism_st.hist_seq++;
		}
	}

	if (!ism_st.tx_busy) {
		rssi_ms += ms;
		if (rssi_ms >= 100u) {
			rssi_ms = 0;
			ism_st.rssi_dbm = (int16_t)rf_ism_rssi_dbm();
			if (!ism_st.rssi_peak_valid || ism_st.rssi_dbm > ism_st.rssi_peak_dbm) {
				ism_st.rssi_peak_dbm = ism_st.rssi_dbm;
				ism_st.rssi_peak_valid = 1;
			}
		}
	}
}
