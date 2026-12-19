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
		"OOK ALL", 433920000u, ISM_MOD_OOK, 0, 2000, ISM_DEC_ALL, 1,
		{ { 0x42, 0x80, 0xE1, 0xF3, 0x20 }, 36, 4, 10000 }
	},
	{
		"Nexus", 433920000u, ISM_MOD_OOK, 0, 1000, ISM_DEC_NEXUS, 1,
		{ { 0x42, 0x80, 0xE1, 0xF3, 0x20 }, 36, 4, 10000 }
	},
	{
		"Oregon v2.1", 433920000u, ISM_MOD_OOK, 0, 1024, ISM_DEC_OREGON_V21, 1,
		{ { 0x1D, 0x20, 0x10, 0xA4, 0x05, 0x22, 0x00, 0x50, 0x00 }, 72, 3, 12000 }
	},
	{
		"Acurite 606", 433920000u, ISM_MOD_OOK, 0, 2500, ISM_DEC_ACURITE_606TX, 1,
		{ { 0xA5, 0x80, 0xE1, 0x00 }, 32, 4, 10000 }
	},
	{
		"Acurite 592", 433920000u, ISM_MOD_OOK, 0, 2500, ISM_DEC_ACURITE_592TXR, 1,
		{ { 0x41, 0x23, 0x44, 0x32, 0x09, 0x49, 0x00 }, 56, 4, 10000 }
	},
	{
		"LaCrosse", 433920000u, ISM_MOD_OOK, 0, 2400, ISM_DEC_LACROSSE_TX141, 1,
		{ { 0x55, 0x02, 0xD5, 0x37, 0x00 }, 40, 4, 10000 }
	},
	{
		"EV1527", 433920000u, ISM_MOD_ASK, 0, 1500, ISM_DEC_EV1527, 1,
		{ { 0xA5, 0x5A, 0x01 }, 24, 5, 11000 }
	},
	{
		"Prologue", 433920000u, ISM_MOD_OOK, 0, 1000, ISM_DEC_PROLOGUE, 1,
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
	.fast_cap_en  = 1,
	.ook_thr_mode = 0,
	.temp_f       = 0,
	.raw_fallback = 1,
};

ism_state_t ism_st;

typedef struct {
	ism_pulse_data_t rx_buf[2];
	ism_bitbuf_t     bb;
	ism_sym_t        tx_syms[ISM_MAX_SYMS];
	int16_t          interp_hist[8];
} ism_ws_t;

_Static_assert(sizeof(ism_ws_t) <= DVMEM_N, "ism_ws_t exceeds dvmem");
static inline ism_ws_t *ws_ptr(void) { return (ism_ws_t *)(void *)dvmem; }

static inline int ism_use_fast_cap(const ism_chan_t *ch)
{
	return (ch->mod_type != ISM_MOD_2FSK) && ch->fast_cap && ism_cfg.fast_cap_en;
}

// 3x windowed-sinc interpolator (Q14, identical to src/sonde/sonde.c and src/ssdv.c)
static const int16_t ism_sph[3][8] = {
	{    0,   0,     0, 16384,     0,     0,   0,    0 },
	{ -213, 911, -2705, 13365,  6414, -1891, 604, -101 },
	{ -101, 604, -1891,  6414, 13365, -2705, 911, -213 },
};

// ---- RX Slicer State ----
static volatile uint8_t rx_pkt_ready, rx_cap_idx, rx_ready_idx, rx_ready_from_wrap;
static int32_t  s_pk, s_fl, s_dc, s_amp;
static int32_t  s_prev;
static uint8_t  s_lvl;
static uint32_t s_samp_idx;
static uint32_t s_edge_samp, s_edge_frac;
static uint16_t s_cur_mark;
static uint32_t rssi_ms, tx_elapsed_ms;

// ---- Fast RSSI Envelope Slicer State (portable) ----
#define ISM_T3_POLL_US     80u	// 12.5 kHz RSSI poll (~18 us SPI read -> ~22% CPU)
#define ISM_RSSI_MIN_SNR   12u	// 6.0 dB minimum peak-to-floor span (0.5 dB/LSB)
#define ISM_RSSI_PK_DIV    40u	// decay peak by 0.5 dB every 40 ticks (~3.2 ms -> 0.16 dB/ms)
#define ISM_RSSI_FL_DIV    64u	// raise floor by 0.5 dB every 64 ticks (~5.1 ms)

static uint8_t  fc_init, fc_lvl;
static uint16_t fc_prev_raw, fc_pk_raw, fc_fl_raw, fc_mark_us;
static uint16_t fc_pk_div, fc_fl_div;
static uint32_t fc_dur_us, fc_edge_frac_us;
static volatile uint16_t fc_last_raw, fc_win_peak_raw, fc_pkt_peak_raw, rx_ready_peak_raw;

// ---- Timer 3 Fast-Cap & TX State ----
static volatile uint8_t  tx_done_flag, t3_rx_on;
static volatile int      tx_idx, tx_n;
static volatile uint8_t  tx_rep_cur, tx_rep_tot, tx_is_fsk;
static volatile uint16_t tx_gap_us;

void ism433_rx_rssi_sample(uint16_t raw, uint32_t dt_us)
{
	if (!ism_st.active || ism_st.tx_busy || dvmem_owner != DV_ISM433) return;
	raw &= 0x1FFu;
	if (dt_us == 0) dt_us = ISM_T3_POLL_US;
	if (dt_us > 65000u) dt_us = 65000u;

	fc_last_raw = raw;
	if (raw > fc_win_peak_raw) fc_win_peak_raw = raw;

	if (!fc_init) {
		fc_init = 1;
		fc_lvl = 0;
		fc_prev_raw = raw;
		fc_fl_raw = raw;
		fc_pk_raw = raw;
		fc_pk_div = 0;
		fc_fl_div = 0;
		fc_dur_us = 0;
		fc_edge_frac_us = 0;
		fc_mark_us = 0;
		fc_pkt_peak_raw = raw;
		return;
	}

	int32_t thr, hyst;
	if (ism_cfg.ook_thr_mode == 1) {
		thr = (int32_t)rf_ism_dbm_to_raw(-85);
		hyst = 4;	// 2.0 dB hysteresis
	} else {
		if (raw > fc_pk_raw) { fc_pk_raw = raw; fc_pk_div = 0; }
		else if (++fc_pk_div >= ISM_RSSI_PK_DIV) {
			fc_pk_div = 0;
			if (fc_pk_raw > fc_fl_raw + 2u) fc_pk_raw--;
		}
		if (raw < fc_fl_raw) { fc_fl_raw = raw; fc_fl_div = 0; }
		else if (fc_lvl == 0u && ++fc_fl_div >= ISM_RSSI_FL_DIV) {
			fc_fl_div = 0;
			if (fc_fl_raw + 2u < fc_pk_raw) fc_fl_raw++;
		}
		uint16_t span = (fc_pk_raw > fc_fl_raw) ? (uint16_t)(fc_pk_raw - fc_fl_raw) : 0u;
		if (span >= ISM_RSSI_MIN_SNR) {
			thr = (int32_t)fc_fl_raw + (int32_t)(span / 2u);
			hyst = (int32_t)(span / 6u);
			if (hyst < 3) hyst = 3;
			if (hyst > 12) hyst = 12;
		} else {
			thr = (int32_t)fc_fl_raw + (int32_t)ISM_RSSI_MIN_SNR;
			hyst = 3;
		}
	}

	uint8_t want = fc_lvl;
	int32_t cross_thr = thr;
	if (!fc_lvl && (int32_t)raw >= thr + hyst) { want = 1u; cross_thr = thr + hyst; }
	else if (fc_lvl && (int32_t)raw <= thr - hyst) { want = 0u; cross_thr = thr - hyst; }

	fc_dur_us += dt_us;
	if (fc_lvl == 1u && raw > fc_pkt_peak_raw) fc_pkt_peak_raw = raw;

	ism_ws_t *ws = ws_ptr();
	ism_pulse_data_t *cap = &ws->rx_buf[rx_cap_idx];

	if (want != fc_lvl) {
		int32_t d = (int32_t)raw - (int32_t)fc_prev_raw;
		int32_t frac_i = d ? ((cross_thr - (int32_t)fc_prev_raw) * (int32_t)dt_us / d) : (int32_t)(dt_us / 2u);
		if (frac_i < 0) frac_i = 0;
		if (frac_i > (int32_t)dt_us) frac_i = (int32_t)dt_us;
		uint32_t frac_us = (uint32_t)frac_i;

		int32_t seg_i = (int32_t)fc_dur_us - (int32_t)dt_us + (int32_t)frac_us - (int32_t)fc_edge_frac_us;
		if (seg_i < 0) seg_i = 0;
		if (seg_i > 65000) seg_i = 65000;
		uint32_t seg_us = (uint32_t)seg_i;

		if (fc_lvl == 1u) {
			fc_mark_us = (uint16_t)seg_us;
		} else {
			if (cap->num_pulses == 0) fc_pkt_peak_raw = raw;
			if (fc_mark_us >= 50u && cap->num_pulses < ISM_MAX_PULSES) {
				uint16_t n = cap->num_pulses;
				cap->pulse[n] = fc_mark_us;
				cap->gap[n] = (uint16_t)seg_us;
				cap->num_pulses = (uint16_t)(n + 1);
				ism_st.rx_pulses++;
				fc_mark_us = 0;
			}
		}
		fc_lvl = want;
		fc_dur_us = dt_us;
		fc_edge_frac_us = frac_us;
	} else if (fc_lvl == 0u && fc_dur_us > 15000u) {
		if (cap->num_pulses >= 12u && !rx_pkt_ready) {
			uint16_t n = cap->num_pulses;
			if (fc_mark_us >= 50u && n < ISM_MAX_PULSES) {
				cap->pulse[n] = fc_mark_us;
				cap->gap[n] = 15000u;
				cap->num_pulses = (uint16_t)(n + 1);
			}
			rx_ready_idx = rx_cap_idx;
			rx_ready_peak_raw = fc_pkt_peak_raw;
			rx_ready_from_wrap = 0;
			rx_cap_idx ^= 1u;
			ws->rx_buf[rx_cap_idx].num_pulses = 0;
			fc_mark_us = 0;
			fc_pkt_peak_raw = fc_fl_raw;
			WX_SYNC();
			rx_pkt_ready = 1;
		} else if (cap->num_pulses > 0 && cap->num_pulses < 12u) {
			cap->num_pulses = 0;
			fc_mark_us = 0;
			fc_pkt_peak_raw = fc_fl_raw;
		}
	}

	if (ws->rx_buf[rx_cap_idx].num_pulses >= ISM_MAX_PULSES && !rx_pkt_ready) {
		rx_ready_idx = rx_cap_idx;
		rx_ready_peak_raw = fc_pkt_peak_raw;
		rx_ready_from_wrap = 0;
		rx_cap_idx ^= 1u;
		ws->rx_buf[rx_cap_idx].num_pulses = 0;
		fc_mark_us = 0;
		fc_pkt_peak_raw = fc_fl_raw;
		WX_SYNC();
		rx_pkt_ready = 1;
	}

	fc_prev_raw = raw;
}

#if defined(__csky__)
#include "../hw.h"
#define T3(o)   REG(0x14000028u + (o))
#define IRQ_T3  3

static uint32_t fc_last_ticks, fc_tick_rem;

static void t3_rx_isr(void)
{
	(void)T3(0x0C);
	if (!ism_st.active || ism_st.tx_busy || rf_transmitting() || dvmem_owner != DV_ISM433) return;
	uint16_t raw = rf_ism_rssi_raw();
	uint32_t now_ticks = board_ticks();
	uint32_t d_ticks = now_ticks - fc_last_ticks;
	fc_last_ticks = now_ticks;
	fc_tick_rem += d_ticks;
	uint32_t dt_us = fc_tick_rem / 84u;
	fc_tick_rem %= 84u;
	ism433_rx_rssi_sample(raw, dt_us);
}

static void t3_rx_start(void)
{
	if (t3_rx_on || ism_st.tx_busy) return;
	fc_last_ticks = board_ticks();
	fc_tick_rem = 0;
	irq_set(IRQ_T3, t3_rx_isr);
	T3(0x08) = 0;
	T3(0x00) = 84u * ISM_T3_POLL_US;	// 80 us poll (12.5 kHz)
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
		memset(ws->interp_hist, 0, sizeof(ws->interp_hist));
	}
	rx_cap_idx = 0;
	rx_ready_idx = 0;
	rx_pkt_ready = 0;
	rx_ready_peak_raw = 0;
	rx_ready_from_wrap = 0;
	s_pk = 0; s_fl = 0; s_dc = 0; s_amp = 0;
	s_prev = 0; s_lvl = 0;
	s_samp_idx = 0; s_edge_samp = 0; s_edge_frac = 0;
	s_cur_mark = 0;
	fc_init = 0; fc_lvl = 0;
	fc_prev_raw = 0; fc_pk_raw = 0; fc_fl_raw = 0;
	fc_pk_div = 0; fc_fl_div = 0;
	fc_dur_us = 0; fc_edge_frac_us = 0; fc_mark_us = 0;
	fc_last_raw = 0; fc_win_peak_raw = 0; fc_pkt_peak_raw = 0;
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
	if (!ism_st.freq_hz) ism_st.freq_hz = ism_channels[ch_idx].freq_hz;
	ism_st.rx_pulses = 0;
	rx_reset_slicer();

	const ism_chan_t *ch = &ism_channels[ch_idx];
	int is_fsk = (ch->mod_type == ISM_MOD_2FSK);
	radio_ism433(1, chan_tuned_hz(ch_idx), is_fsk);
	if (ism_use_fast_cap(ch)) t3_rx_start();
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
	if (ism_use_fast_cap(ch)) t3_rx_start();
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

static void pcm_push_sample(int32_t s, int is_fsk, uint32_t dt_num, uint32_t dt_den)
{
	ism_ws_t *ws = ws_ptr();
	int32_t thr, hyst;
	if (is_fsk) {
		s_dc += (s - s_dc) >> 9;
		int32_t dev = s - s_dc;
		if (dev < 0) dev = -dev;
		if (dev > s_amp) s_amp += (dev - s_amp) >> 3;
		else             s_amp -= (s_amp - dev) >> 9;
		thr = s_dc;
		hyst = s_amp >> 2;
		if (hyst < 200) hyst = 200;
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
		if (span < 1200) span = 1200;
		thr = s_fl + span / 2;
		hyst = span / 8;
	}

	uint8_t want = s_lvl;
	int32_t cross_thr = thr;
	if (!s_lvl && s > thr + hyst) { want = 1; cross_thr = thr + hyst; }
	else if (s_lvl && s < thr - hyst) { want = 0; cross_thr = thr - hyst; }

	if (want != s_lvl) {
		int32_t d = s - s_prev;
		int32_t frac_q = d ? ((cross_thr - s_prev) * (int32_t)dt_num / d) : (int32_t)(dt_num / 2u);
		if (frac_q < 0) frac_q = 0;
		if (frac_q > (int32_t)dt_num) frac_q = (int32_t)dt_num;
		uint32_t frac_u = (uint32_t)frac_q;
		int64_t dur_num = (int64_t)(s_samp_idx - s_edge_samp) * (int64_t)dt_num + (int64_t)frac_q - (int64_t)s_edge_frac;
		int32_t dur_i = (int32_t)(dur_num / (int64_t)dt_den);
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
		s_edge_frac = frac_u;
	} else if (s_lvl == 0u && !rx_pkt_ready) {
		uint32_t gap_us = (uint32_t)(((uint64_t)(s_samp_idx - s_edge_samp) * (uint64_t)dt_num) / (uint64_t)dt_den);
		ism_pulse_data_t *cap = &ws->rx_buf[rx_cap_idx];
		if (gap_us > 15000u) {
			if (cap->num_pulses >= 12u) {
				uint16_t idx = cap->num_pulses;
				if (s_cur_mark >= 50u && idx < ISM_MAX_PULSES) {
					cap->pulse[idx] = s_cur_mark;
					cap->gap[idx] = 15000u;
					cap->num_pulses = (uint16_t)(idx + 1);
				}
				rx_ready_idx = rx_cap_idx;
				rx_ready_from_wrap = 0;
				rx_cap_idx ^= 1u;
				ws->rx_buf[rx_cap_idx].num_pulses = 0;
				s_cur_mark = 0;
				WX_SYNC();
				rx_pkt_ready = 1;
			} else if (cap->num_pulses > 0) {
				cap->num_pulses = 0;
				s_cur_mark = 0;
			}
		}
	}

	if (ws->rx_buf[rx_cap_idx].num_pulses >= ISM_MAX_PULSES && !rx_pkt_ready) {
		rx_ready_idx = rx_cap_idx;
		rx_ready_from_wrap = (uint8_t)(is_fsk ? 1u : 0u);
		rx_cap_idx ^= 1u;
		ws->rx_buf[rx_cap_idx].num_pulses = 0;
		WX_SYNC();
		rx_pkt_ready = 1;
	}
	s_prev = s;
	s_samp_idx++;
}

void ism433_rx_samples(const int16_t *pcm, int n)
{
	if (!ism_st.active || ism_st.tx_busy || t3_rx_on || dvmem_owner != DV_ISM433) return;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	int is_fsk = (ch->mod_type == ISM_MOD_2FSK);
	ism_ws_t *ws = ws_ptr();

	if (is_fsk) {
		for (int i = 0; i < n; i++) {
			for (int k = 0; k < 7; k++) ws->interp_hist[k] = ws->interp_hist[k + 1];
			ws->interp_hist[7] = pcm[i];
			for (int p = 0; p < 3; p++) {
				int32_t acc = 0;
				for (int k = 0; k < 8; k++) acc += (int32_t)ws->interp_hist[k] * ism_sph[p][k];
				pcm_push_sample(acc >> 14, 1, 125u, 3u);
			}
		}
	} else {
		for (int i = 0; i < n; i++) {
			pcm_push_sample((int32_t)pcm[i], 0, 125u, 1u);
		}
	}
}

static int start_tx_syms(int n_syms, int is_fsk, uint16_t dev_hz, uint8_t repeats, uint16_t gap_us)
{
	if (!ism_st.active || ism_st.tx_busy || n_syms <= 0 || n_syms > ISM_MAX_SYMS) return 0;
	if (dvmem_owner != DV_ISM433) return 0;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	t3_stop();

	if (!rf_ism_tx_begin(chan_tuned_hz(ism_st.ch_idx), is_fsk, ism_cfg.tx_power, dev_hz)) {
		if (ism_use_fast_cap(ch)) t3_rx_start();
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
	if (ism_use_fast_cap(ch)) t3_rx_start();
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
		if (ism_use_fast_cap(ch)) t3_rx_start();
	}

	if (rx_pkt_ready) {
		WX_SYNC();
		ism_ws_t *ws = ws_ptr();
		const ism_pulse_data_t *pkt = &ws->rx_buf[rx_ready_idx];
		uint8_t from_wrap = rx_ready_from_wrap;
		int16_t pkt_rssi = t3_rx_on ? (int16_t)rf_ism_raw_to_dbm(rx_ready_peak_raw) : ism_st.rssi_dbm;
		const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
		ism_result_t res;
		int ok = ism433_decode_pulses_bb(pkt, ch->decoder_id, ism_cfg.dec_mask, ch->baud_bps, pkt_rssi, &ws->bb, &res);
		if (!ok && ism_cfg.raw_fallback && ch->decoder_id == ISM_DEC_ALL) {
			ok = ism433_decode_raw_pulses_bb(pkt, pkt_rssi, &ws->bb, &res);
		}
		if (!from_wrap || ok) ism_st.rx_packets++;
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
			if (t3_rx_on) {
				uint16_t live_raw = fc_last_raw;
				uint16_t peak_raw = fc_win_peak_raw;
				fc_win_peak_raw = live_raw;
				ism_st.rssi_dbm = (int16_t)rf_ism_raw_to_dbm(live_raw);
				int16_t win_pk = (int16_t)rf_ism_raw_to_dbm(peak_raw);
				if (!ism_st.rssi_peak_valid || win_pk > ism_st.rssi_peak_dbm) {
					ism_st.rssi_peak_dbm = win_pk;
					ism_st.rssi_peak_valid = 1;
				}
			} else {
				ism_st.rssi_dbm = (int16_t)rf_ism_rssi_dbm();
				if (!ism_st.rssi_peak_valid || ism_st.rssi_dbm > ism_st.rssi_peak_dbm) {
					ism_st.rssi_peak_dbm = ism_st.rssi_dbm;
					ism_st.rssi_peak_valid = 1;
				}
			}
		}
	}
}
