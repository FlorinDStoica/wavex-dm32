// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: narrowband 433.92 MHz ISM RX capture engine (Dual 24 kHz AM audio + 10 kHz Timer 3 RSSI).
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
	{ "OOK ALL",     433920000u, ISM_MOD_OOK,  0,     2000, ISM_DEC_ALL,            1 },
	{ "Nexus",       433920000u, ISM_MOD_OOK,  0,     1000, ISM_DEC_NEXUS,          1 },
	{ "Oregon v2.1", 433920000u, ISM_MOD_OOK,  0,     1024, ISM_DEC_OREGON_V21,     1 },
	{ "Acurite 606", 433920000u, ISM_MOD_OOK,  0,     2500, ISM_DEC_ACURITE_606TX,  1 },
	{ "Acurite 592", 433920000u, ISM_MOD_OOK,  0,     2500, ISM_DEC_ACURITE_592TXR, 1 },
	{ "LaCrosse",    433920000u, ISM_MOD_OOK,  0,     2400, ISM_DEC_LACROSSE_TX141, 1 },
	{ "EV1527",      433920000u, ISM_MOD_ASK,  0,     1500, ISM_DEC_EV1527,         1 },
	{ "Prologue",    433920000u, ISM_MOD_OOK,  0,     1000, ISM_DEC_PROLOGUE,       1 },
	{ "2-FSK 4k8",   433920000u, ISM_MOD_2FSK, 5000,  4800, ISM_DEC_FSK_NB,         0 },
	{ "2-FSK 9k6",   433920000u, ISM_MOD_2FSK, 10000, 9600, ISM_DEC_FSK_NB,         0 },
};
const int ism_chan_count = (int)(sizeof(ism_channels) / sizeof(ism_channels[0]));

ism_cfg_t ism_cfg = {
	.dec_mask     = 0xFFu,
	.freq_trim_hz = 0,
	.fast_cap_en  = 2,	// Dual: 24 kHz AM audio envelope + 10 kHz Timer 3 RSSI in parallel
	.ook_thr_mode = 0,
	.temp_f       = 0,
	.raw_fallback = 1,
	.scan_433     = 0,
};

ism_state_t ism_st;

typedef struct {
	ism_pulse_data_t rx_pcm_buf[2];
	ism_pulse_data_t rx_rssi_buf[2];
	ism_pulse_data_t inv_tmp;
	ism_bitbuf_t     bb;
	int16_t          interp_hist[8];
} ism_ws_t;

_Static_assert(sizeof(ism_ws_t) <= DVMEM_N, "ism_ws_t exceeds dvmem");
static inline ism_ws_t *ws_ptr(void) { return (ism_ws_t *)(void *)dvmem; }

static inline int ism_use_fast_cap(const ism_chan_t *ch)
{
	return (ch->mod_type != ISM_MOD_2FSK) && ch->fast_cap && (ism_cfg.fast_cap_en == 1u || ism_cfg.fast_cap_en == 2u);
}

int ism433_uses_t3_fast_cap(void)
{
	if (ism_st.ch_idx >= ism_chan_count) return 0;
	return ism_use_fast_cap(&ism_channels[ism_st.ch_idx]);
}

int ism433_uses_audio_tap(void)
{
	if (ism_st.ch_idx >= ism_chan_count) return 1;
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	if (ch->mod_type == ISM_MOD_2FSK) return 1;
	return (ism_cfg.fast_cap_en != 1u);	// 0 (Tap 24k) or 2 (Dual)
}

// 3x windowed-sinc interpolator (Q14, identical to src/sonde/sonde.c and src/ssdv.c)
static const int16_t ism_sph[3][8] = {
	{    0,   0,     0, 16384,     0,     0,   0,    0 },
	{ -213, 911, -2705, 13365,  6414, -1891, 604, -101 },
	{ -101, 604, -1891,  6414, 13365, -2705, 911, -213 },
};

// ---- RX PCM Slicer State (24 kHz interpolated) ----
static volatile uint8_t rx_pcm_ready, rx_pcm_cap_idx, rx_pcm_ready_idx, rx_pcm_from_wrap;
static int32_t  s_pk, s_dc, s_amp, s_base, s_mad;
static int32_t  s_prev;
static uint8_t  s_lvl, s_inv;
static uint32_t s_samp_idx;
static uint32_t s_edge_samp, s_edge_frac;
static uint16_t s_cur_mark;
static uint32_t rssi_ms, scan_ms;
static uint8_t  scan_idx, last_dec_src;

// ---- Fast RSSI Envelope Slicer State (portable) ----
#define ISM_T3_POLL_US     125u	// 8 kHz RSSI poll (one-shot re-armed; zero T2 contention)
#define ISM_MIN_MARK_US    150u	// reject single-sample <=125 us glitches while keeping 200-208 us short pulses
#define ISM_PCM_MIN_MARK   90u	// preserve 200 us Acurite/LaCrosse pulses quantized at 8 kHz
#define ISM_RSSI_MIN_SNR   12u	// 6.0 dB minimum peak-to-floor span (0.5 dB/LSB)
#define ISM_RSSI_PK_DIV    25u	// decay peak by 0.5 dB every 25 ticks (~3.1 ms -> 0.16 dB/ms)
#define ISM_RSSI_FL_DIV    42u	// raise floor by 0.5 dB every 42 ticks (~5.25 ms)

#ifdef ISM_DEBUG_TRACE
#define ISM_TRACE_N 256
typedef struct { uint16_t raw; uint16_t dt_us; } ism_trace_pt_t;
static ism_trace_pt_t ism_trace[ISM_TRACE_N];
static volatile uint16_t ism_trace_wr;
static volatile uint8_t  ism_trace_armed;

void ism433_trace_arm(int on)
{
	if (on) {
		ism_trace_wr = 0;
		WX_SYNC();
		ism_trace_armed = 1;
	} else {
		ism_trace_armed = 0;
	}
}

int ism433_trace_copy(uint16_t *raw_out, uint16_t *dt_out, int max_n)
{
	if (max_n <= 0) return 0;
	int n = (int)ism_trace_wr;
	if (n > ISM_TRACE_N) n = ISM_TRACE_N;
	if (n > max_n) n = max_n;
	for (int i = 0; i < n; i++) {
		if (raw_out) raw_out[i] = ism_trace[i].raw;
		if (dt_out) dt_out[i] = ism_trace[i].dt_us;
	}
	return n;
}
#endif

static volatile uint8_t  rx_rssi_ready, rx_rssi_cap_idx, rx_rssi_ready_idx;
static volatile uint16_t rx_rssi_peak_raw;
static uint8_t  fc_init, fc_lvl;
static uint16_t fc_prev_raw, fc_pk_raw, fc_fl_raw, fc_mark_us, fc_mark_pk, fc_gap_min;
static uint16_t fc_pk_div, fc_fl_div;
static uint32_t fc_dur_us, fc_edge_frac_us;
static volatile uint16_t fc_last_raw, fc_win_peak_raw, fc_pkt_peak_raw;

// ---- Timer 3 Fast-Cap State ----
static volatile uint8_t  t3_rx_on;

void ism433_rx_rssi_sample(uint16_t raw, uint32_t dt_us)
{
	if (!ism_st.active || dvmem_owner != DV_ISM433) return;
	raw &= 0x1FFu;
	if (dt_us == 0) dt_us = ISM_T3_POLL_US;
	if (dt_us > 65000u) dt_us = 65000u;

	fc_last_raw = raw;
	if (raw > fc_win_peak_raw) fc_win_peak_raw = raw;

#ifdef ISM_DEBUG_TRACE
	if (ism_trace_armed) {
		uint16_t tw = ism_trace_wr;
		if (tw < ISM_TRACE_N) {
			ism_trace[tw].raw = raw;
			ism_trace[tw].dt_us = (uint16_t)dt_us;
			ism_trace_wr = (uint16_t)(tw + 1u);
		} else {
			ism_trace_armed = 0;
		}
	}
#endif

	if (!fc_init) {
		fc_init = 1;
		fc_lvl = 0;
		fc_prev_raw = raw;
		fc_fl_raw = raw;
		fc_pk_raw = raw;
		fc_mark_pk = raw;
		fc_gap_min = raw;
		fc_pk_div = 0;
		fc_fl_div = 0;
		fc_dur_us = 0;
		fc_edge_frac_us = 0;
		fc_mark_us = 0;
		fc_pkt_peak_raw = raw;
		return;
	}

	ism_ws_t *ws = ws_ptr();
	ism_pulse_data_t *cap = &ws->rx_rssi_buf[rx_rssi_cap_idx];
	if (fc_dur_us < 100000u) fc_dur_us += dt_us;

	uint8_t want = fc_lvl;
	int32_t cross_thr = 0;

	if (ism_cfg.ook_thr_mode == 1) {
		int32_t thr = (int32_t)rf_ism_dbm_to_raw(-85);
		int32_t hyst = 4;	// 2.0 dB hysteresis
		if (!fc_lvl && (int32_t)raw >= thr + hyst) { want = 1u; cross_thr = thr + hyst; }
		else if (fc_lvl && (int32_t)raw <= thr - hyst) { want = 0u; cross_thr = thr - hyst; }
	} else {
		// Track quiet floor fast down, slow up only when idle
		if (raw < fc_fl_raw) { fc_fl_raw = raw; fc_fl_div = 0; }
		else if (fc_lvl == 0u && ++fc_fl_div >= ISM_RSSI_FL_DIV) {
			fc_fl_div = 0;
			if (fc_fl_raw + 2u < fc_pk_raw) fc_fl_raw++;
		}
		// Track peak fast up, slow down (4x faster during >15 ms quiet idle so strong blockers cannot blind weaker sensors)
		if (raw > fc_pk_raw) { fc_pk_raw = raw; fc_pk_div = 0; }
		else {
			uint16_t div = (fc_lvl == 0u && fc_dur_us > 15000u) ? (ISM_RSSI_PK_DIV / 4u) : ISM_RSSI_PK_DIV;
			if (++fc_pk_div >= div) {
				fc_pk_div = 0;
				if (fc_pk_raw > fc_fl_raw + 2u) fc_pk_raw--;
			}
		}

		if (!fc_lvl) {
			if (fc_dur_us > 15000u || cap->num_pulses == 0u) {
				int32_t thr_rise = (int32_t)fc_fl_raw + (int32_t)ISM_RSSI_MIN_SNR;
				if ((int32_t)raw >= thr_rise) { want = 1u; cross_thr = thr_rise; }
			} else {
				if (raw < fc_gap_min) fc_gap_min = raw;
				int32_t v_thr = (int32_t)fc_gap_min + 6;	// +3.0 dB rise from local gap valley
				int32_t f_thr = (int32_t)fc_fl_raw + 10;	// +5.0 dB above quiet floor
				int32_t thr_rise = v_thr > f_thr ? v_thr : f_thr;
				if ((int32_t)raw >= thr_rise) { want = 1u; cross_thr = thr_rise; }
			}
		} else {
			if (raw > fc_mark_pk) fc_mark_pk = raw;
			uint16_t mspan = (fc_mark_pk > fc_fl_raw) ? (uint16_t)(fc_mark_pk - fc_fl_raw) : 0u;
			uint16_t drop = (uint16_t)((mspan * 85u) >> 8);	// ~mspan / 3
			if (drop < 7u) drop = 7u;
			if (drop > 14u) drop = 14u;
			int32_t thr_fall = (int32_t)fc_mark_pk - (int32_t)drop;
			int32_t min_fall = (int32_t)fc_fl_raw + 4;
			if (thr_fall < min_fall) thr_fall = min_fall;
			if ((int32_t)raw <= thr_fall) { want = 0u; cross_thr = thr_fall; }
		}
	}

	if (fc_lvl == 1u && raw > fc_pkt_peak_raw) fc_pkt_peak_raw = raw;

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
			fc_gap_min = raw;
		} else {
			if (cap->num_pulses == 0) fc_pkt_peak_raw = raw;
			if (fc_mark_us >= ISM_MIN_MARK_US && cap->num_pulses < ISM_MAX_PULSES) {
				uint16_t n = cap->num_pulses;
				cap->pulse[n] = fc_mark_us;
				cap->gap[n] = (uint16_t)seg_us;
				cap->num_pulses = (uint16_t)(n + 1);
				ism_st.rx_pulses++;
			}
			fc_mark_us = 0;
			fc_mark_pk = raw;
		}
		fc_lvl = want;
		fc_dur_us = dt_us;
		fc_edge_frac_us = frac_us;
	} else if (fc_lvl == 0u && fc_dur_us > 15000u) {
		if (cap->num_pulses >= 12u && !rx_rssi_ready) {
			uint16_t n = cap->num_pulses;
			if (fc_mark_us >= ISM_MIN_MARK_US && n < ISM_MAX_PULSES) {
				cap->pulse[n] = fc_mark_us;
				cap->gap[n] = 15000u;
				cap->num_pulses = (uint16_t)(n + 1);
			}
			rx_rssi_ready_idx = rx_rssi_cap_idx;
			rx_rssi_peak_raw = fc_pkt_peak_raw;
			rx_rssi_cap_idx ^= 1u;
			ws->rx_rssi_buf[rx_rssi_cap_idx].num_pulses = 0;
			fc_mark_us = 0;
			fc_pkt_peak_raw = fc_fl_raw;
			WX_SYNC();
			rx_rssi_ready = 1;
		} else if (cap->num_pulses > 0 && cap->num_pulses < 12u) {
			cap->num_pulses = 0;
			fc_mark_us = 0;
			fc_pkt_peak_raw = fc_fl_raw;
		}
	}

	if (ws->rx_rssi_buf[rx_rssi_cap_idx].num_pulses >= ISM_MAX_PULSES && !rx_rssi_ready) {
		rx_rssi_ready_idx = rx_rssi_cap_idx;
		rx_rssi_peak_raw = fc_pkt_peak_raw;
		rx_rssi_cap_idx ^= 1u;
		ws->rx_rssi_buf[rx_rssi_cap_idx].num_pulses = 0;
		fc_mark_us = 0;
		fc_pkt_peak_raw = fc_fl_raw;
		WX_SYNC();
		rx_rssi_ready = 1;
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
	T3(0x08) = 0;
	(void)T3(0x0C);
	if (!ism_st.active || rf_transmitting() || dvmem_owner != DV_ISM433) {
		t3_rx_on = 0;
		irq_enable(IRQ_T3, 0);
		return;
	}
	uint16_t raw = rf_ism_rssi_raw();
	uint32_t now_ticks = board_ticks();
	uint32_t d_ticks = now_ticks - fc_last_ticks;
	fc_last_ticks = now_ticks;
	fc_tick_rem += d_ticks;
	uint32_t dt_us = (uint32_t)(((uint64_t)fc_tick_rem * 51130563ULL) >> 32);
	fc_tick_rem -= dt_us * 84u;
	if (fc_tick_rem >= 84u) { dt_us++; fc_tick_rem -= 84u; }
	ism433_rx_rssi_sample(raw, dt_us);
	// Re-arm as one-shot: guarantees main loop always gets breathing room between samples
	T3(0x00) = 84u * ISM_T3_POLL_US;
	(void)T3(0x0C);
	T3(0x08) = 0x03;
}

static void t3_rx_start(void)
{
	if (t3_rx_on) return;
	fc_last_ticks = board_ticks();
	fc_tick_rem = 0;
	irq_set(IRQ_T3, t3_rx_isr);
	T3(0x08) = 0;
	(void)T3(0x0C);
	T3(0x00) = 84u * ISM_T3_POLL_US;	// 100 us one-shot re-armed poll (10 kHz)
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
#else
static void t3_rx_start(void) { t3_rx_on = 0; }
static void t3_stop(void) { t3_rx_on = 0; }
#endif

static void rx_reset_slicer(void)
{
	if (dvmem_owner == DV_ISM433) {
		ism_ws_t *ws = ws_ptr();
		ws->rx_pcm_buf[0].num_pulses = 0;
		ws->rx_pcm_buf[1].num_pulses = 0;
		ws->rx_rssi_buf[0].num_pulses = 0;
		ws->rx_rssi_buf[1].num_pulses = 0;
		memset(ws->interp_hist, 0, sizeof(ws->interp_hist));
	}
	rx_pcm_cap_idx = 0;
	rx_pcm_ready_idx = 0;
	rx_pcm_ready = 0;
	rx_pcm_from_wrap = 0;
	rx_rssi_cap_idx = 0;
	rx_rssi_ready_idx = 0;
	rx_rssi_ready = 0;
	rx_rssi_peak_raw = 0;
	s_pk = 0; s_dc = 0; s_amp = 0;
	s_base = 0; s_mad = 60;
	s_prev = 0; s_lvl = 0; s_inv = 0;
	s_samp_idx = 0; s_edge_samp = 0; s_edge_frac = 0;
	s_cur_mark = 0;
	fc_init = 0; fc_lvl = 0;
	fc_prev_raw = 0; fc_pk_raw = 0; fc_fl_raw = 0;
	fc_mark_pk = 0; fc_gap_min = 0;
	fc_pk_div = 0; fc_fl_div = 0;
	fc_dur_us = 0; fc_edge_frac_us = 0; fc_mark_us = 0;
	fc_last_raw = 0; fc_win_peak_raw = 0; fc_pkt_peak_raw = 0;
	scan_ms = 0;
}

static uint32_t chan_tuned_hz(int ch_idx)
{
	if (ch_idx < 0) ch_idx = 0;
	if (ch_idx >= ism_chan_count) ch_idx = ism_chan_count - 1;
	uint32_t base = ism_st.freq_hz ? ism_st.freq_hz : ism_channels[ch_idx].freq_hz;
	int32_t f = (int32_t)base + ism_cfg.freq_trim_hz;
	return (uint32_t)f;
}

void ism433_select_channel(int ch_idx)
{
	if (ch_idx < 0) ch_idx = 0;
	if (ch_idx >= ism_chan_count) ch_idx = ism_chan_count - 1;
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
	t3_stop();
	rssi_ms = 0;
	scan_ms = 0;
	scan_idx = 0;
	last_dec_src = 0xFFu;
	if (ch_idx < 0 || ch_idx >= ism_chan_count) ch_idx = ism_st.ch_idx;
	if (ch_idx < 0 || ch_idx >= ism_chan_count) ch_idx = 0;
	dvmem_owner = DV_ISM433;
	memset(dvmem, 0, sizeof(ism_ws_t));
	ism_st.active = 1;
	ism433_select_channel(ch_idx);
}

void ism433_leave(void)
{
	t3_stop();
	rssi_ms = 0;
	rx_pcm_ready = 0;
	rx_rssi_ready = 0;
	if (!ism_st.active) return;
	ism_st.active = 0;
	radio_ism433(0, 0, 0);
	if (dvmem_owner == DV_ISM433) dvmem_owner = DV_NONE;
}

static void pcm_push_sample(int32_t s, int is_fsk, uint32_t dt_num, uint32_t dt_den)
{
	ism_ws_t *ws = ws_ptr();
	ism_pulse_data_t *cap = &ws->rx_pcm_buf[rx_pcm_cap_idx];
	uint32_t gap_samps = s_samp_idx - s_edge_samp;
	uint32_t idle_samps = (dt_den == 1u) ? 120u : 360u;	// 15000 us at 8 kHz (120) or 24 kHz (360)

	int32_t sig = s;
	int32_t thr = 0, hyst = 0;
	uint8_t want = s_lvl;
	int32_t cross_thr = 0;

	if (is_fsk) {
		s_dc += (s - s_dc) >> 9;
		int32_t dev = s - s_dc;
		if (dev < 0) dev = -dev;
		if (dev > s_amp) s_amp += (dev - s_amp) >> 3;
		else             s_amp -= (s_amp - dev) >> 9;
		thr = s_dc;
		hyst = s_amp >> 2;
		if (hyst < 200) hyst = 200;
		if (!s_lvl && s > thr + hyst) { want = 1u; cross_thr = thr + hyst; }
		else if (s_lvl && s < thr - hyst) { want = 0u; cross_thr = thr - hyst; }
	} else {
		if (s_samp_idx == 0) { s_base = s; s_mad = 60; s_inv = 0; s_pk = 1000; }
		if (s_lvl == 0u) {
			if (gap_samps > idle_samps) {
				s_base += (s - s_base) >> 6;
				int32_t ad = s - s_base;
				if (ad < 0) ad = -ad;
				s_mad += (ad - s_mad) >> 6;
			} else {
				s_base += (s - s_base) >> 10;
			}
		} else {
			s_base += (s - s_base) >> 11;
		}

		int32_t ex = s - s_base;
		if (s_lvl == 0u && cap->num_pulses == 0u) {
			int32_t enter_thr = (ism_cfg.ook_thr_mode == 1) ? 1200 : ((s_mad * 9) >> 1);
			if (enter_thr < 600) enter_thr = 600;
			if (ex > enter_thr) {
				s_inv = 0;
				s_pk = ex;
				sig = ex;
				want = 1u;
				cross_thr = enter_thr;
			} else if (-ex > enter_thr) {
				s_inv = 1;
				s_pk = -ex;
				sig = -ex;
				want = 1u;
				cross_thr = enter_thr;
			} else {
				sig = s_inv ? -ex : ex;
			}
		} else {
			int32_t v = s_inv ? -ex : ex;
			sig = v;
			if (ism_cfg.ook_thr_mode == 1) {
				thr = 1200;
				hyst = 200;
			} else {
				if (v > s_pk) s_pk += (v - s_pk) >> 2;
				else          s_pk -= (s_pk - v) >> 8;
				if (s_pk < 1000) s_pk = 1000;
				thr = s_pk >> 1;
				hyst = s_pk >> 3;
				if (hyst < 150) hyst = 150;
			}
			if (!s_lvl && v > thr + hyst) { want = 1u; cross_thr = thr + hyst; }
			else if (s_lvl && v < thr - hyst) { want = 0u; cross_thr = thr - hyst; }
		}
	}

	uint16_t min_mark = is_fsk ? 50u : ISM_PCM_MIN_MARK;
	if (want != s_lvl) {
		int32_t d = sig - s_prev;
		int32_t frac_q = d ? ((cross_thr - s_prev) * (int32_t)dt_num / d) : (int32_t)(dt_num / 2u);
		if (frac_q < 0) frac_q = 0;
		if (frac_q > (int32_t)dt_num) frac_q = (int32_t)dt_num;
		uint32_t frac_u = (uint32_t)frac_q;
		uint32_t ds = s_samp_idx - s_edge_samp;
		if (ds > 2000u) ds = 2000u;	// clamp before multiply (> 83 ms) so 32-bit math never overflows
		int32_t dur_num = (int32_t)(ds * dt_num) + frac_q - (int32_t)s_edge_frac;
		int32_t dur_i = (dt_den == 1u) ? dur_num : (int32_t)(((int64_t)dur_num * 21846) >> 16);
		if (dur_i < 0) dur_i = 0;
		if (dur_i > 65000) dur_i = 65000;
		uint32_t dur_us = (uint32_t)dur_i;

		if (s_lvl == 1u) {
			s_cur_mark = (uint16_t)dur_us;
		} else if (s_cur_mark >= min_mark && cap->num_pulses < ISM_MAX_PULSES) {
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
	} else if (s_lvl == 0u && !rx_pcm_ready) {
		if (gap_samps > idle_samps) {
			if (cap->num_pulses >= 12u) {
				uint16_t idx = cap->num_pulses;
				if (s_cur_mark >= min_mark && idx < ISM_MAX_PULSES) {
					cap->pulse[idx] = s_cur_mark;
					cap->gap[idx] = 15000u;
					cap->num_pulses = (uint16_t)(idx + 1);
				}
				rx_pcm_ready_idx = rx_pcm_cap_idx;
				rx_pcm_from_wrap = 0;
				rx_pcm_cap_idx ^= 1u;
				ws->rx_pcm_buf[rx_pcm_cap_idx].num_pulses = 0;
				s_cur_mark = 0;
				WX_SYNC();
				rx_pcm_ready = 1;
			} else if (cap->num_pulses > 0) {
				cap->num_pulses = 0;
				s_cur_mark = 0;
			}
		}
	}

	if (ws->rx_pcm_buf[rx_pcm_cap_idx].num_pulses >= ISM_MAX_PULSES && !rx_pcm_ready) {
		rx_pcm_ready_idx = rx_pcm_cap_idx;
		rx_pcm_from_wrap = (uint8_t)(is_fsk ? 1u : 0u);
		rx_pcm_cap_idx ^= 1u;
		ws->rx_pcm_buf[rx_pcm_cap_idx].num_pulses = 0;
		WX_SYNC();
		rx_pcm_ready = 1;
	}
	s_prev = sig;
	s_samp_idx++;
}

void ism433_rx_samples(const int16_t *pcm, int n)
{
	if (!pcm || n <= 0 || !ism_st.active || dvmem_owner != DV_ISM433) return;
	if (!ism433_uses_audio_tap()) return;
	if (ism_st.ch_idx >= ism_chan_count) return;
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

void ism433_clear_history(void)
{
	ism_st.hist_n = 0;
	memset(ism_st.hist, 0, sizeof(ism_st.hist));
	ism_st.rx_pulses = 0;
	ism_st.rx_packets = 0;
	ism_st.rx_decoded = 0;
	ism_st.rssi_peak_valid = 0;
	last_dec_src = 0xFFu;
	ism_st.hist_seq++;
}

static void ism_commit_result(ism_result_t *res, uint8_t src_id)
{
	uint32_t now = millis();
	res->ts_ms = now;
	res->freq_hz = chan_tuned_hz(ism_st.ch_idx);
	res->rx_count = 1;
	res->ts_valid = 0;

	if (ism_st.hist_n > 0 &&
	    ism_st.hist[0].dec_id == res->dec_id &&
	    ism_st.hist[0].id == res->id &&
	    ism_st.hist[0].raw_bits == res->raw_bits &&
	    memcmp(ism_st.hist[0].raw, res->raw, sizeof(res->raw)) == 0) {
		uint32_t dt = now - ism_st.hist[0].ts_ms;
		if (src_id != last_dec_src && dt <= 150u) {
			if (res->rssi_dbm > ism_st.hist[0].rssi_dbm) ism_st.hist[0].rssi_dbm = res->rssi_dbm;
			last_dec_src = src_id;
			return;
		}
		if (dt <= 2000u) {
			ism_st.hist[0].ts_ms = now;
			ism_st.hist[0].rssi_dbm = res->rssi_dbm;
			ism_st.hist[0].freq_hz = res->freq_hz;
			ism_st.hist[0].ts_valid = 0;
			if (ism_st.hist[0].rx_count < 999u) ism_st.hist[0].rx_count++;
			last_dec_src = src_id;
			ism_st.rx_decoded++;
			ism_st.hist_seq++;
			return;
		}
	}

	for (int i = ISM_HIST_N - 1; i > 0; i--) ism_st.hist[i] = ism_st.hist[i - 1];
	ism_st.hist[0] = *res;
	if (ism_st.hist_n < ISM_HIST_N) ism_st.hist_n++;
	last_dec_src = src_id;
	ism_st.rx_decoded++;
	ism_st.hist_seq++;
}

static void ism_process_packet(const ism_pulse_data_t *pkt, uint8_t from_wrap, int16_t pkt_rssi, uint8_t src_id, int allow_raw)
{
	ism_ws_t *ws = ws_ptr();
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];
	ism_result_t res;
	int ok = ism433_decode_pulses_bb_inv(pkt, ch->decoder_id, ism_cfg.dec_mask, ch->baud_bps, pkt_rssi, &ws->bb, &ws->inv_tmp, &res);
	if (!ok && allow_raw && ism_cfg.raw_fallback && ch->decoder_id == ISM_DEC_ALL) {
		ok = ism433_decode_raw_pulses_bb(pkt, pkt_rssi, &ws->bb, &res);
	}
	if (!from_wrap || ok) ism_st.rx_packets++;
	if (ok) ism_commit_result(&res, src_id);
}

void ism433_tick(uint32_t ms)
{
	if (!ism_st.active || dvmem_owner != DV_ISM433) return;
	if (ism_st.ch_idx >= ism_chan_count) return;
	ism_ws_t *ws = ws_ptr();
	const ism_chan_t *ch = &ism_channels[ism_st.ch_idx];

	if (rx_rssi_ready) {
		WX_SYNC();
		const ism_pulse_data_t *pkt = &ws->rx_rssi_buf[rx_rssi_ready_idx];
		int16_t pkt_rssi = (int16_t)rf_ism_raw_to_dbm(rx_rssi_peak_raw);
		ism_process_packet(pkt, 0, pkt_rssi, 1u, 1);
		WX_SYNC();
		rx_rssi_ready = 0;
	}

	if (rx_pcm_ready) {
		WX_SYNC();
		const ism_pulse_data_t *pkt = &ws->rx_pcm_buf[rx_pcm_ready_idx];
		uint8_t from_wrap = rx_pcm_from_wrap;
		int allow_raw = 1;
#if defined(__csky__)
		if (ch->mod_type != ISM_MOD_2FSK && t3_rx_on) {
			if (fc_win_peak_raw < fc_fl_raw + 6u && rx_rssi_peak_raw < fc_fl_raw + 6u) {
				allow_raw = 0;
			}
		}
#endif
		ism_process_packet(pkt, from_wrap, ism_st.rssi_dbm, 0u, allow_raw);
		WX_SYNC();
		rx_pcm_ready = 0;
	}

	rssi_ms += ms;
	if (rssi_ms >= 100u) {
		rssi_ms = 0;
		if (t3_rx_on) {
#if defined(__csky__)
			uint32_t psr = irq_off();
#endif
			uint16_t live_raw = fc_last_raw;
			uint16_t peak_raw = fc_win_peak_raw;
			fc_win_peak_raw = live_raw;
#if defined(__csky__)
			irq_restore(psr);
#endif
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

	if (ism_cfg.scan_433 != 0 && ch->mod_type != ISM_MOD_2FSK) {
		if (ws->rx_pcm_buf[rx_pcm_cap_idx].num_pulses > 0 ||
		    ws->rx_rssi_buf[rx_rssi_cap_idx].num_pulses > 0 ||
		    fc_lvl || s_lvl) {
			return;
		}
		scan_ms += ms;
		if (scan_ms >= 3000u) {
			scan_ms = 0;
			static const uint32_t f_duo[2] = { 433920000u, 433945000u };
			static const uint32_t f_saw[6] = { 433895000u, 433910000u, 433920000u, 433935000u, 433945000u, 433955000u };
			uint32_t next_hz;
			if (ism_cfg.scan_433 == 1u) {
				scan_idx = (uint8_t)((scan_idx + 1u) % 2u);
				next_hz = f_duo[scan_idx];
			} else {
				scan_idx = (uint8_t)((scan_idx + 1u) % 6u);
				next_hz = f_saw[scan_idx];
			}
			ism433_set_freq(next_hz);
		}
	}
}
