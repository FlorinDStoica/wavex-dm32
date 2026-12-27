// SPDX-License-Identifier: GPL-3.0-or-later
// Host PC unit tests for WaveX DM-32 narrowband ISM433 (OOK/ASK/2-FSK RX).
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "ism/ism433.h"
#include "ism/ism433_bits.h"
#include "dvmem.h"

// Minimal stubs for standalone linking without radio.c / rf.c / board.c
void radio_ism433(int on, uint32_t hz, int is_fsk) { (void)on; (void)hz; (void)is_fsk; }
static char test_rf_section = 'A';
int  rf_ism_rssi_dbm(void) { return -85; }
uint16_t rf_ism_rssi_raw(void) { return test_rf_section == 'B' ? 222 : 150; }
int  rf_ism_raw_to_dbm(uint16_t raw) { return (int)((raw & 0x1FFu) >> 1) - 160 - (test_rf_section == 'B' ? 36 : 0); }
uint16_t rf_ism_dbm_to_raw(int dbm)
{
	int v = (dbm + 160 + (test_rf_section == 'B' ? 36 : 0)) * 2;
	if (v < 0) v = 0;
	if (v > 511) v = 511;
	return (uint16_t)v;
}
uint32_t rf_rx_max(void) { return 1300000000u; }
static uint32_t test_now_ms = 1000;
uint32_t millis(void) { return test_now_ms; }
void c7_audio_flush(void) {}

static void syms_to_pulses(const ism_sym_t *syms, int n_syms, int repeats, int jitter_pct, ism_pulse_data_t *pd)
{
	pd->num_pulses = 0;
	for (int rep = 0; rep < repeats; rep++) {
		for (int i = 0; i + 1 < n_syms; i += 2) {
			if (pd->num_pulses >= ISM_MAX_PULSES) break;
			int32_t m = syms[i].duration_us;
			int32_t g = syms[i + 1].duration_us;
			if (jitter_pct) {
				int sign = ((i + rep) & 1) ? 1 : -1;
				m += sign * (m * jitter_pct / 100);
				g -= sign * (g * jitter_pct / 100);
			}
			uint16_t idx = pd->num_pulses++;
			pd->pulse[idx] = (uint16_t)m;
			pd->gap[idx] = (uint16_t)g;
		}
	}
	if (pd->num_pulses > 0 && pd->gap[pd->num_pulses - 1] < 10000u) {
		pd->gap[pd->num_pulses - 1] = 10500u;
	}
}

static void test_433_roundtrips(void)
{
	ism_sym_t syms[ISM_MAX_SYMS];
	ism_pulse_data_t pd;
	ism_result_t res;

	// 1. Nexus (36-bit OOK_PPM)
	{
		uint8_t raw[5] = { 0x42, 0x80, 0xE1, 0xF3, 0x20 }; // ID=0x42, bat=1, CH1, temp=22.5C, hum=50%
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 2, 8, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_ALL, 0x7Fu, 1000, -78, &res));
		assert(res.dec_id == ISM_DEC_NEXUS);
		assert(res.id == 0x42);
		assert(res.channel == 1);
		assert(res.temp_c_x10 == 225);
		assert(res.humidity == 50);
		assert(res.crc_ok == 1);
	}

	// 2. Acurite 606TX (32-bit OOK_PPM)
	{
		uint8_t raw[4] = { 0xA5, 0x80, 0xE1, 0x00 };
		int n = ism433_encode_frame(ISM_DEC_ACURITE_606TX, raw, 32, 2500, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 1, 5, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_ALL, 0x7Fu, 2500, -82, &res));
		assert(res.dec_id == ISM_DEC_ACURITE_606TX);
		assert(res.id == 0xA5);
		assert(res.temp_c_x10 == 225);
		assert(res.crc_ok == 1);
		// Corrupt 1 bit and verify rejection
		pd.gap[5] = (pd.gap[5] > 3000) ? 2000 : 4000;
		assert(!ism433_decode_pulses(&pd, ISM_DEC_ACURITE_606TX, 0x7Fu, 2500, -82, &res));
	}

	// 3. Acurite 592TXR (56-bit OOK_PWM)
	{
		// CH1 (00), ID=0x123, bat=1, hum=50%, temp=22.5C -> 1225 = (9<<7)|73
		uint8_t raw[7] = { 0x01, 0x23, 0x40, 50, 9, 73, 0 };
		int n = ism433_encode_frame(ISM_DEC_ACURITE_592TXR, raw, 56, 2500, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 1, 5, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_ACURITE_592TXR, 0x7Fu, 2500, -80, &res));
		assert(res.id == 0x0123);
		assert(res.temp_c_x10 == 225);
		assert(res.humidity == 50);
		assert(res.crc_ok == 1);
	}

	// 4. LaCrosse TX141 (40-bit OOK_PWM)
	{
		// ID=0x55, bat=1 (bit7=0), CH1, temp=22.5C -> 725 = 0x2D5, hum=55
		uint8_t raw[5] = { 0x55, 0x02, 0xD5, 55, 0 };
		int n = ism433_encode_frame(ISM_DEC_LACROSSE_TX141, raw, 40, 2400, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 1, 5, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_LACROSSE_TX141, 0x7Fu, 2400, -84, &res));
		assert(res.id == 0x55);
		assert(res.temp_c_x10 == 225);
		assert(res.humidity == 55);
		assert(res.crc_ok == 1);
	}

	// 5. EV1527 (24-bit ASK PWM) + glitch resilience test
	{
		uint8_t raw[3] = { 0xA5, 0x5A, 0x03 };
		int n = ism433_encode_frame(ISM_DEC_EV1527, raw, 24, 1500, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 2, 5, &pd);
		// Inject a 160 us noise spike at pulse 0 to verify robust percentile T_short estimation
		memmove(&pd.pulse[1], &pd.pulse[0], (size_t)pd.num_pulses * sizeof(uint16_t));
		memmove(&pd.gap[1], &pd.gap[0], (size_t)pd.num_pulses * sizeof(uint16_t));
		pd.pulse[0] = 160; pd.gap[0] = 5000; pd.num_pulses++;
		assert(ism433_decode_pulses(&pd, ISM_DEC_EV1527, 0xFFu, 1500, -75, &res));
		assert(res.id == 0xA55A0u);
		assert(strcmp(res.state, "KEY 0x3") == 0);
	}

	// 6. Oregon Scientific v2.1 (Manchester, with 8% jitter)
	{
		// THGR122N: 0x1D 0x20, ch=1, id=0xA4, bat=1(0), temp=22.5C -> 5,2,2, sign=0, hum=50 -> 0,5
		uint8_t raw[9] = { 0x1D, 0x20, 0x10, 0xA4, 0x05, 0x22, 0x00, 0x50, 0x00 };
		int n = ism433_encode_frame(ISM_DEC_OREGON_V21, raw, 72, 1024, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 1, 8, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_OREGON_V21, 0xFFu, 1024, -79, &res));
		assert(res.dec_id == ISM_DEC_OREGON_V21);
		assert(res.temp_c_x10 == 225);
		assert(res.humidity == 50);
		assert(res.crc_ok == 1);
	}

	// 7. Narrowband 2-FSK 4800 bps
	{
		uint8_t raw[4] = { 0x42, 0x80, 0xE1, 50 };
		int n = ism433_encode_frame(ISM_DEC_FSK_NB, raw, 32, 4800, syms, ISM_MAX_SYMS);
		assert(n > 0);
		pd.num_pulses = 0;
		for (int i = 0; i < n; ) {
			uint16_t m = (syms[i].level == 1) ? syms[i++].duration_us : 0;
			uint16_t g = (i < n && syms[i].level == 0) ? syms[i++].duration_us : 208;
			if (!m && i < n) continue;
			uint16_t idx = pd.num_pulses++;
			pd.pulse[idx] = m;
			pd.gap[idx] = g;
		}
		assert(ism433_decode_pulses(&pd, ISM_DEC_FSK_NB, 0xFFu, 4800, -88, &res));
		assert(res.id == 0x42);
		assert(res.temp_c_x10 == 225);
		assert(res.humidity == 50);
		assert(res.crc_ok == 1);
	}

	// 8. Prologue (36-bit OOK_PPM)
	{
		uint8_t raw[5] = { 0x95, 0x28, 0x0E, 0x13, 0x20 }; // type=9, ID=0x52, bat=1, CH1, temp=22.5C, hum=50%
		int n = ism433_encode_frame(ISM_DEC_PROLOGUE, raw, 36, 1000, syms, ISM_MAX_SYMS);
		assert(n > 0);
		syms_to_pulses(syms, n, 2, 5, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_ALL, 0xFFu, 1000, -80, &res));
		assert(res.dec_id == ISM_DEC_PROLOGUE);
		assert(res.id == 0x52);
		assert(res.channel == 1);
		assert(res.temp_c_x10 == 225);
		assert(res.humidity == 50);
		assert(res.crc_ok == 1);
	}
}

static void test_channel_table_bw(void)
{
	assert(ism_chan_count == 10);
	for (int i = 0; i < ism_chan_count; i++) {
		const ism_chan_t *ch = &ism_channels[i];
		assert(ch->freq_hz >= 400000000u && ch->freq_hz <= 470000000u);
		assert(ch->dev_hz <= 12000u);
		assert(ch->baud_bps <= 19200u);
	}
}

static void feed_ism_syms_pcm(const ism_sym_t *syms, int n_syms, int reps, int is_fsk)
{
	int16_t blk[80]; int nblk = 0;
	int16_t lo = is_fsk ? -4000 : 0, hi = 4000;
	for (int i = 0; i < 16; i++) {
		blk[nblk++] = lo;
		if (nblk == 80) { ism433_rx_samples(blk, nblk); nblk = 0; ism433_tick(10); }
	}
	int32_t rem_us = 0;
	for (int rep = 0; rep < reps; rep++) {
		for (int s = 0; s < n_syms; s++) {
			int32_t dur = (int32_t)syms[s].duration_us + rem_us;
			int16_t val = syms[s].level ? hi : lo;
			while (dur >= 125) {
				blk[nblk++] = val;
				if (nblk == 80) { ism433_rx_samples(blk, nblk); nblk = 0; ism433_tick(10); }
				dur -= 125;
			}
			rem_us = dur;
		}
	}
	for (int i = 0; i < 160; i++) {
		blk[nblk++] = lo;
		if (nblk == 80) { ism433_rx_samples(blk, nblk); nblk = 0; ism433_tick(10); }
	}
	if (nblk) ism433_rx_samples(blk, nblk);
	ism433_tick(100);
}

static void test_ism433_pcm_e2e(void)
{
	ism_sym_t syms[ISM_MAX_SYMS];
	ism433_enter(0); // OOK ALL @ 433.9200 MHz
	ism433_clear_history();

	// 1. Nexus via 8 kHz PCM + duplicate burst deduplication
	{
		uint8_t raw[5] = { 0x42, 0x80, 0xE1, 0xF3, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms = 2000;
		feed_ism_syms_pcm(syms, n, 3, 0);
		assert(ism_st.hist_n == 1);
		assert(ism_st.hist[0].dec_id == ISM_DEC_NEXUS);
		assert(ism_st.hist[0].temp_c_x10 == 225);
		assert(ism_st.hist[0].rx_count == 1);
		// Second identical burst within 2000 ms increments rx_count without duplicating slot
		test_now_ms = 2500;
		feed_ism_syms_pcm(syms, n, 3, 0);
		assert(ism_st.hist_n == 1);
		assert(ism_st.hist[0].rx_count == 2);
	}

	// 2. Oregon v2.1 via 8 kHz PCM
	{
		uint8_t raw[9] = { 0x1D, 0x20, 0x10, 0xA4, 0x05, 0x22, 0x00, 0x50, 0x00 };
		int n = ism433_encode_frame(ISM_DEC_OREGON_V21, raw, 72, 1024, syms, ISM_MAX_SYMS);
		test_now_ms = 6000;
		feed_ism_syms_pcm(syms, n, 2, 0);
		assert(ism_st.hist[0].dec_id == ISM_DEC_OREGON_V21);
		assert(ism_st.hist[0].temp_c_x10 == 225);
		assert(ism_st.hist[0].humidity == 50);
	}

	// 3. Prologue via 8 kHz PCM
	{
		uint8_t raw[5] = { 0x95, 0x28, 0x0E, 0x13, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_PROLOGUE, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms = 9000;
		feed_ism_syms_pcm(syms, n, 3, 0);
		assert(ism_st.hist[0].dec_id == ISM_DEC_PROLOGUE);
		assert(ism_st.hist[0].id == 0x52);
	}

	// 4. Acurite 592TXR (channel 4 must work on host PCM path!)
	{
		ism433_select_channel(4);
		uint8_t raw[7] = { 0x01, 0x23, 0x40, 50, 9, 73, 0 };
		int n = ism433_encode_frame(ISM_DEC_ACURITE_592TXR, raw, 56, 2500, syms, ISM_MAX_SYMS);
		test_now_ms = 12000;
		feed_ism_syms_pcm(syms, n, 2, 0);
		assert(ism_st.hist[0].dec_id == ISM_DEC_ACURITE_592TXR);
		assert(ism_st.hist[0].id == 0x0123);
	}

	// 5. Unknown OOK burst -> RAW-OOK fallback
	{
		ism433_select_channel(0);
		int n = 0;
		for (int i = 0; i < 20; i++) {
			syms[n++] = (ism_sym_t){ (i & 1) ? 750 : 250, 1 };
			syms[n++] = (ism_sym_t){ 750, 0 };
		}
		test_now_ms = 15000;
		feed_ism_syms_pcm(syms, n, 1, 0);
		assert(ism_st.hist[0].dec_id == ISM_DEC_RAW);
		assert(strcmp(ism_st.hist[0].model, "RAW-OOK") == 0);
	}

	// 6. 2-FSK 4800 bps via 8 kHz PCM
	{
		ism433_select_channel(8); // 2-FSK 4k8
		uint8_t raw[4] = { 0x42, 0x80, 0xE1, 50 };
		int n = ism433_encode_frame(ISM_DEC_FSK_NB, raw, 32, 4800, syms, ISM_MAX_SYMS);
		test_now_ms = 18000;
		feed_ism_syms_pcm(syms, n, 1, 1);
		assert(ism_st.hist[0].dec_id == ISM_DEC_FSK_NB);
		assert(ism_st.hist[0].id == 0x42);
		assert(ism_st.hist[0].temp_c_x10 == 225);
	}

	ism433_clear_history();
	assert(ism_st.hist_n == 0);
	ism433_leave();
}

static void test_ism_history_ring(void)
{
	ism_sym_t syms[ISM_MAX_SYMS];
	ism433_enter(1); // Nexus
	ism433_clear_history();
	assert(ism_st.hist_n == 0);

	// 12 distinct Nexus IDs spaced 3000ms apart -> ring holds 10, newest at [0], oldest 2 evicted
	test_now_ms = 10000;
	for (uint8_t id = 1; id <= 12; id++) {
		uint8_t raw[5] = { id, 0x80, 0xE1, 0xF3, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		assert(n > 0);
		test_now_ms += 3000;
		feed_ism_syms_pcm(syms, n, 2, 0);
	}
	assert(ism_st.hist_n == 10);
	assert(ism_st.hist[0].id == 12);
	assert(ism_st.hist[9].id == 3);
	assert(ism_st.hist[0].freq_hz == 433920000u);

	// Duplicate within 2000ms increments rx_count without growing hist_n
	uint8_t raw12[5] = { 12, 0x80, 0xE1, 0xF3, 0x20 };
	int n12 = ism433_encode_frame(ISM_DEC_NEXUS, raw12, 36, 1000, syms, ISM_MAX_SYMS);
	test_now_ms += 500;
	feed_ism_syms_pcm(syms, n12, 2, 0);
	assert(ism_st.hist_n == 10);
	assert(ism_st.hist[0].id == 12);
	assert(ism_st.hist[0].rx_count == 2);

	ism433_clear_history();
	assert(ism_st.hist_n == 0);
	ism433_leave();
}

static void test_ism_audit_regressions(void)
{
	// 1. Bounded raw state formatting: 512 pulses with 10000 us pulses must not overflow out->state[16]
	ism_pulse_data_t pd;
	memset(&pd, 0, sizeof(pd));
	pd.num_pulses = 512;
	for (int i = 0; i < 512; i++) {
		pd.pulse[i] = 10000;
		pd.gap[i] = (i == 511) ? 15000 : 1000;
	}
	ism_result_t res;
	memset(&res, 0xAA, sizeof(res));
	assert(ism433_decode_raw_pulses(&pd, -75, &res) == 1);
	assert(strlen(res.state) < sizeof(res.state));

	// 2. dvmem lifecycle on enter / leave + channel switch preserves custom frequency
	ism433_enter(0);
	assert(ism_st.active == 1 && dvmem_owner == DV_ISM433);
	ism433_set_freq(433915000u);
	assert(ism_st.freq_hz == 433915000u);
	ism433_select_channel(1);
	assert(ism_st.ch_idx == 1 && ism_st.freq_hz == 433915000u);
	ism433_select_channel(8);
	assert(ism_st.ch_idx == 8 && ism_st.freq_hz == 433915000u);
	ism433_set_freq(433920000u);
	ism433_leave();
	assert(ism_st.active == 0 && dvmem_owner == DV_NONE);

	// 3. All-zero payload rejection (real-device false CRC OK regression)
	{
		// Acurite-606TX: 32 short gaps (all zero bits)
		memset(&pd, 0, sizeof(pd));
		pd.num_pulses = 32;
		for (int i = 0; i < 32; i++) {
			pd.pulse[i] = 500;
			pd.gap[i] = (i == 31) ? 12000 : 2000;
		}
		assert(ism433_decode_pulses(&pd, ISM_DEC_ACURITE_606TX, 0xFFu, 2500, -106, &res) == 0);
	}
	{
		// LaCrosse-TX141: 4 sync pulses + 40 short PWM pulses (all zero bits)
		memset(&pd, 0, sizeof(pd));
		pd.num_pulses = 44;
		for (int i = 0; i < 4; i++) { pd.pulse[i] = 833; pd.gap[i] = 833; }
		for (int i = 4; i < 44; i++) {
			pd.pulse[i] = 208;
			pd.gap[i] = (i == 43) ? 12000 : 417;
		}
		assert(ism433_decode_pulses(&pd, ISM_DEC_LACROSSE_TX141, 0xFFu, 2400, -104, &res) == 0);
	}
	{
		// EV1527: 2 repeated rows of 24 short PWM pulses (all zero bits)
		memset(&pd, 0, sizeof(pd));
		pd.num_pulses = 48;
		for (int i = 0; i < 24; i++) {
			pd.pulse[i] = 350;
			pd.gap[i] = (i == 23) ? 10850 : 1050;
			pd.pulse[24 + i] = 350;
			pd.gap[24 + i] = (i == 23) ? 15000 : 1050;
		}
		assert(ism433_decode_pulses(&pd, ISM_DEC_EV1527, 0xFFu, 1500, -106, &res) == 0);
	}
	{
		// 2-FSK NB: 0x2DD4 sync + 5 zero bytes
		ism_sym_t syms[ISM_MAX_SYMS];
		uint8_t pkt[9] = { 0xAA, 0xAA, 0x2D, 0xD4, 0, 0, 0, 0, 0 };
		uint16_t bit_us = 208;
		int n = 0;
		uint8_t cur_lvl = 2;
		uint16_t run = 0;
		for (int i = 0; i < 72; i++) {
			uint8_t bit = (pkt[i >> 3] >> (7 - (i & 7))) & 1u;
			if (bit == cur_lvl && run < 64) run++;
			else {
				if (cur_lvl != 2) syms[n++] = (ism_sym_t){ (uint16_t)(run * bit_us), cur_lvl };
				cur_lvl = bit; run = 1;
			}
		}
		if (run) syms[n++] = (ism_sym_t){ (uint16_t)(run * bit_us), cur_lvl };
		syms_to_pulses(syms, n, 1, 0, &pd);
		assert(ism433_decode_pulses(&pd, ISM_DEC_FSK_NB, 0xFFu, 4800, -105, &res) == 0);
	}
}

static uint32_t test_rng = 0x12345678u;
static int32_t next_noise(int amp)
{
	test_rng = test_rng * 1664525u + 1013904223u;
	int32_t v = (int32_t)((test_rng >> 16) % (uint32_t)(2 * amp + 1)) - amp;
	return v;
}

static void feed_ism_rssi_noise(uint32_t ms, uint16_t floor_raw, int amp, uint32_t poll_us)
{
	uint32_t n = (ms * 1000u) / poll_us;
	uint32_t acc_us = 0;
	for (uint32_t i = 0; i < n; i++) {
		int32_t v = (int32_t)floor_raw + next_noise(amp);
		if (v < 0) v = 0;
		if (v > 511) v = 511;
		ism433_rx_rssi_sample((uint16_t)v, poll_us);
		acc_us += poll_us;
		if (acc_us >= 10000u) { acc_us -= 10000u; ism433_tick(10); }
	}
	ism433_tick(20);
}

static void feed_ism_syms_rssi(const ism_sym_t *syms, int n_syms, int reps, uint16_t floor_raw, uint16_t peak_raw, uint32_t poll_us)
{
	feed_ism_rssi_noise(20, floor_raw, 2, poll_us);
	int32_t rem_us = 0;
	uint32_t acc_us = 0;
	for (int rep = 0; rep < reps; rep++) {
		for (int s = 0; s < n_syms; s++) {
			int32_t dur = (int32_t)syms[s].duration_us + rem_us;
			uint16_t base = syms[s].level ? peak_raw : floor_raw;
			while (dur >= (int32_t)poll_us) {
				int32_t v = (int32_t)base + next_noise(2);
				if (v < 0) v = 0;
				if (v > 511) v = 511;
				ism433_rx_rssi_sample((uint16_t)v, poll_us);
				acc_us += poll_us;
				if (acc_us >= 10000u) { acc_us -= 10000u; ism433_tick(10); }
				dur -= (int32_t)poll_us;
			}
			rem_us = dur;
		}
	}
	feed_ism_rssi_noise(25, floor_raw, 2, poll_us);
}

static void test_rssi_protocols_for_section(char sec, uint16_t floor_raw, uint16_t peak_raw)
{
	ism_sym_t syms[ISM_MAX_SYMS];
	test_rf_section = sec;
	ism_cfg.ook_thr_mode = 0;
	ism433_enter(0);
	ism433_clear_history();

	// Noise-floor rejection: 200 ms of +/- 4 raw (+/- 2 dB) must produce 0 pulses / 0 packets
	feed_ism_rssi_noise(200, floor_raw, 4, 80);
	assert(ism_st.rx_pulses == 0);
	assert(ism_st.rx_packets == 0);
	assert(ism_st.hist_n == 0);

	// 1. Nexus
	{
		uint8_t raw[5] = { 0x42, 0x80, 0xE1, 0xF3, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 3, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_NEXUS);
		assert(ism_st.hist[0].id == 0x42);
		assert(ism_st.hist[0].temp_c_x10 == 225);
		assert(ism_st.hist[0].humidity == 50);
	}
	// 2. Oregon v2.1
	{
		uint8_t raw[9] = { 0x1D, 0x20, 0x10, 0xA4, 0x05, 0x22, 0x00, 0x50, 0x00 };
		int n = ism433_encode_frame(ISM_DEC_OREGON_V21, raw, 72, 1024, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 2, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_OREGON_V21);
		assert(ism_st.hist[0].temp_c_x10 == 225);
		assert(ism_st.hist[0].humidity == 50);
	}
	// 3. Acurite 606TX
	{
		uint8_t raw[4] = { 0xA5, 0x80, 0xE1, 0x00 };
		int n = ism433_encode_frame(ISM_DEC_ACURITE_606TX, raw, 32, 2500, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 2, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_ACURITE_606TX);
		assert(ism_st.hist[0].id == 0xA5);
		assert(ism_st.hist[0].temp_c_x10 == 225);
	}
	// 4. Acurite 592TXR (200/400 us pulses!)
	{
		uint8_t raw[7] = { 0x01, 0x23, 0x40, 50, 9, 73, 0 };
		int n = ism433_encode_frame(ISM_DEC_ACURITE_592TXR, raw, 56, 2500, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 2, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_ACURITE_592TXR);
		assert(ism_st.hist[0].id == 0x0123);
	}
	// 5. LaCrosse TX141 (208/417 us pulses!)
	{
		uint8_t raw[5] = { 0x55, 0x02, 0xD5, 55, 0 };
		int n = ism433_encode_frame(ISM_DEC_LACROSSE_TX141, raw, 40, 2400, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 2, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_LACROSSE_TX141);
		assert(ism_st.hist[0].id == 0x55);
	}
	// 6. EV1527
	{
		uint8_t raw[3] = { 0xA5, 0x5A, 0x01 };
		int n = ism433_encode_frame(ISM_DEC_EV1527, raw, 24, 1500, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 3, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_EV1527);
		assert(ism_st.hist[0].id == 0xA55A0u);
	}
	// 7. Prologue
	{
		uint8_t raw[5] = { 0x95, 0x28, 0x0E, 0x13, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_PROLOGUE, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 3, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_PROLOGUE);
		assert(ism_st.hist[0].id == 0x52);
	}
	// 8. Stale short-glitch purge before a valid Nexus burst
	{
		for (int g = 0; g < 5; g++) {
			for (int k = 0; k < 4; k++) ism433_rx_rssi_sample(peak_raw, 80);
			for (int k = 0; k < 4; k++) ism433_rx_rssi_sample(floor_raw, 80);
		}
		feed_ism_rssi_noise(20, floor_raw, 2, 80);
		uint8_t raw[5] = { 0x77, 0x80, 0xE1, 0xF3, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 3, floor_raw, peak_raw, 80);
		assert(ism_st.hist[0].dec_id == ISM_DEC_NEXUS);
		assert(ism_st.hist[0].id == 0x77);
	}

	ism433_leave();
}

static void test_ism433_rssi_e2e(void)
{
	test_rssi_protocols_for_section('A', 96, 160);
	test_rssi_protocols_for_section('B', 168, 240);

	// Verify ism433_uses_t3_fast_cap() reflects channel mod and fast_cap_en toggle
	ism_cfg.fast_cap_en = 1;
	ism433_enter(0); // OOK ALL
	assert(ism433_uses_t3_fast_cap() == 1);
	ism_cfg.fast_cap_en = 0;
	assert(ism433_uses_t3_fast_cap() == 0);
	ism_cfg.fast_cap_en = 1;
	ism433_select_channel(8); // 2-FSK 4k8
	assert(ism433_uses_t3_fast_cap() == 0);
	ism433_leave();

	// Fixed threshold (-85 dBm) on Section B: raw threshold = (-85 + 160 + 36) * 2 = 222
	ism_sym_t syms[ISM_MAX_SYMS];
	test_rf_section = 'B';
	ism_cfg.ook_thr_mode = 1;
	ism433_enter(1); // Nexus
	ism433_clear_history();

	// Noise floor (168 +/- 4) must produce 0 pulses / 0 packets
	feed_ism_rssi_noise(200, 168, 4, 100);
	assert(ism_st.rx_pulses == 0 && ism_st.rx_packets == 0 && ism_st.hist_n == 0);

	// Weak signal below -85 dBm (peak 200 = -96 dBm) must stay silent
	{
		uint8_t raw[5] = { 0x42, 0x80, 0xE1, 0xF3, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 3, 168, 200, 100);
		assert(ism_st.hist_n == 0);
	}

	// Strong signal above -85 dBm (peak 240 = -76 dBm) must decode
	{
		uint8_t raw[5] = { 0x42, 0x80, 0xE1, 0xF3, 0x20 };
		int n = ism433_encode_frame(ISM_DEC_NEXUS, raw, 36, 1000, syms, ISM_MAX_SYMS);
		test_now_ms += 3000;
		feed_ism_syms_rssi(syms, n, 3, 168, 240, 100);
		assert(ism_st.hist_n == 1 && ism_st.hist[0].dec_id == ISM_DEC_NEXUS && ism_st.hist[0].id == 0x42);
	}

	ism_cfg.ook_thr_mode = 0;
	test_rf_section = 'A';
	ism433_leave();
}

static void test_ism433_fsk_noise_and_24k(void)
{
	ism433_enter(8); // 2-FSK 4k8
	ism433_clear_history();

	// 500 ms of alternating pseudo-random FM discriminator noise (+/- 8000) -> 0 packets, 0 decodes
	int16_t blk[80];
	for (int chunk = 0; chunk < 50; chunk++) {
		for (int i = 0; i < 80; i++) {
			int32_t sign = (i & 1) ? 1 : -1;
			blk[i] = (int16_t)(sign * (4000 + (next_noise(4000))));
		}
		ism433_rx_samples(blk, 80);
		ism433_tick(10);
	}
	assert(ism_st.rx_packets == 0);
	assert(ism_st.hist_n == 0);

	// Follow immediately with a valid 4800 bps 2-FSK frame
	ism_sym_t syms[ISM_MAX_SYMS];
	uint8_t raw[4] = { 0x42, 0x80, 0xE1, 50 };
	int n = ism433_encode_frame(ISM_DEC_FSK_NB, raw, 32, 4800, syms, ISM_MAX_SYMS);
	test_now_ms += 3000;
	feed_ism_syms_pcm(syms, n, 1, 1);
	assert(ism_st.hist_n == 1);
	assert(ism_st.hist[0].dec_id == ISM_DEC_FSK_NB);
	assert(ism_st.hist[0].id == 0x42);
	assert(ism_st.hist[0].temp_c_x10 == 225);

	ism433_leave();
}

static void test_ism_bounds_and_glitch(void)
{
	ism_pulse_data_t pd;
	ism_result_t res;
	ism_sym_t syms[ISM_MAX_SYMS];

	// 1. Truncated pulse trains must return 0 cleanly
	static const uint16_t trunc_n[] = { 0, 1, 7, 11 };
	memset(&pd, 0, sizeof(pd));
	for (unsigned k = 0; k < sizeof(trunc_n) / sizeof(trunc_n[0]); k++) {
		pd.num_pulses = trunc_n[k];
		assert(ism433_decode_pulses(&pd, ISM_DEC_ALL, 0xFFu, 1000, -80, &res) == 0);
		assert(ism433_decode_raw_pulses(&pd, -80, &res) == 0);
	}

	// 2. Malformed num_pulses > ISM_MAX_PULSES must not crash or read OOB
	for (int i = 0; i < ISM_MAX_PULSES; i++) { pd.pulse[i] = 500; pd.gap[i] = 1000; }
	pd.num_pulses = 600;
	(void)ism433_decode_pulses(&pd, ISM_DEC_ALL, 0xFFu, 1000, -80, &res);
	(void)ism433_decode_raw_pulses(&pd, -80, &res);

	// 3. enc_oregon_v21 must reject bits < 72 (prevents 1-byte over-read)
	uint8_t raw8[8] = { 0x1D, 0x20, 0x10, 0xA4, 0x05, 0x22, 0x00, 0x50 };
	assert(ism433_encode_frame(ISM_DEC_OREGON_V21, raw8, 64, 1024, syms, ISM_MAX_SYMS) == 0);

	// 4. RSSI slicer: fc_init guard, flat RSSI (d == 0), and 100 us single-sample glitch rejection
	ism_cfg.ook_thr_mode = 0;
	ism_cfg.fast_cap_en = 1;
	test_rf_section = 'A';
	ism433_enter(0);
	ism433_clear_history();
	ism433_rx_rssi_sample(100, 100); // fc_init sample
	for (int i = 0; i < 20; i++) ism433_rx_rssi_sample(100, 100); // flat (d == 0)
	ism433_rx_rssi_sample(220, 100); // single-sample 100 us glitch
	ism433_rx_rssi_sample(100, 100);
	for (int i = 0; i < 160; i++) ism433_rx_rssi_sample(100, 100);
	ism433_tick(10);
	assert(ism_st.rx_pulses == 0);
	assert(ism_st.rx_packets == 0);

	// 5. Fixed threshold mode (-85 dBm): 150 on Section A, 222 on Section B
	test_rf_section = 'A';
	assert(rf_ism_dbm_to_raw(-85) == 150u);
	test_rf_section = 'B';
	assert(rf_ism_dbm_to_raw(-85) == 222u);
	test_rf_section = 'A';

	// 6. Enter/leave ownership symmetry
	assert(dvmem_owner == DV_ISM433);
	ism433_leave();
	assert(dvmem_owner == DV_NONE);
}

static void test_nexus_user_sensors(void)
{
	ism_sym_t syms[ISM_MAX_SYMS];
	ism_pulse_data_t pd;
	ism_result_t res;

	// Sensor 1: ID 239 (0xEF), CH 1, BAT OK, 5.6 C, 78%
	uint8_t s1[5] = { 0xEF, 0x80, 0x38, 0xF4, 0xE0 };
	int ns = ism433_encode_frame(ISM_DEC_NEXUS, s1, 36, 1000, syms, ISM_MAX_SYMS);
	assert(ns > 0);
	syms_to_pulses(syms, ns, 3, 0, &pd);
	assert(ism433_decode_pulses(&pd, ISM_DEC_NEXUS, 0xFFu, 1000, -72, &res) == 1);
	assert(res.id == 239 && res.channel == 1 && res.battery_ok == 1);
	assert(res.temp_c_x10 == 56 && res.humidity == 78 && res.crc_ok == 1);

	// Sensor 2: ID 19 (0x13), CH 3, BAT OK, 7.7 C, 67%
	uint8_t s2[5] = { 0x13, 0xA0, 0x4D, 0xF4, 0x30 };
	ns = ism433_encode_frame(ISM_DEC_NEXUS, s2, 36, 1000, syms, ISM_MAX_SYMS);
	assert(ns > 0);
	syms_to_pulses(syms, ns, 3, 0, &pd);
	assert(ism433_decode_pulses(&pd, ISM_DEC_NEXUS, 0xFFu, 1000, -78, &res) == 1);
	assert(res.id == 19 && res.channel == 3 && res.battery_ok == 1);
	assert(res.temp_c_x10 == 77 && res.humidity == 67 && res.crc_ok == 1);
}

static void test_ook_inverted_and_ac_coupled_pcm(void)
{
	ism_cfg.fast_cap_en = 0; // Tap 24k
	ism_cfg.ook_thr_mode = 0;
	ism433_enter(0); // OOK ALL
	ism433_clear_history();

	// Inverted polarity (0 / -4000) Nexus-TH ID 239
	uint8_t s1[5] = { 0xEF, 0x80, 0x38, 0xF4, 0xE0 };
	ism_sym_t syms[ISM_MAX_SYMS];
	int ns = ism433_encode_frame(ISM_DEC_NEXUS, s1, 36, 1000, syms, ISM_MAX_SYMS);
	assert(ns > 0);
	int16_t blk[80]; int nblk = 0;
	for (int i = 0; i < 40; i++) {
		blk[nblk++] = 0;
		if (nblk == 80) { ism433_rx_samples(blk, nblk); nblk = 0; ism433_tick(10); }
	}
	int32_t rem_us = 0;
	for (int rep = 0; rep < 3; rep++) {
		for (int s = 0; s < ns; s++) {
			int32_t dur = (int32_t)syms[s].duration_us + rem_us;
			int16_t val = syms[s].level ? -4000 : 0;
			while (dur >= 125) {
				blk[nblk++] = (int16_t)(val + next_noise(80));
				if (nblk == 80) { ism433_rx_samples(blk, nblk); nblk = 0; ism433_tick(10); }
				dur -= 125;
			}
			rem_us = dur;
		}
	}
	for (int i = 0; i < 200; i++) {
		blk[nblk++] = (int16_t)next_noise(80);
		if (nblk == 80) { ism433_rx_samples(blk, nblk); nblk = 0; ism433_tick(10); }
	}
	if (nblk) ism433_rx_samples(blk, nblk);
	ism433_tick(20);
	assert(ism_st.hist_n >= 1);
	assert(ism_st.hist[0].dec_id == ISM_DEC_NEXUS && ism_st.hist[0].id == 239);
	assert(ism_st.hist[0].temp_c_x10 == 56 && ism_st.hist[0].humidity == 78);

	// 300 ms pure +-350 AM hiss must produce 0 false decodes
	ism433_clear_history();
	for (int i = 0; i < 2400; i += 80) {
		for (int k = 0; k < 80; k++) blk[k] = (int16_t)next_noise(350);
		ism433_rx_samples(blk, 80);
		ism433_tick(10);
	}
	assert(ism_st.hist_n == 0);
	ism433_leave();
}

static void test_rssi_slow_decay_and_blocker_recovery(void)
{
	ism_cfg.fast_cap_en = 1;
	ism_cfg.ook_thr_mode = 0;
	ism433_enter(0);
	ism433_clear_history();

	// Simulate FD6818 slow 0x67 decay (tau = 600 us) on Nexus-TH ID 239
	uint8_t s1[5] = { 0xEF, 0x80, 0x38, 0xF4, 0xE0 };
	ism_sym_t syms[ISM_MAX_SYMS];
	int ns = ism433_encode_frame(ISM_DEC_NEXUS, s1, 36, 1000, syms, ISM_MAX_SYMS);
	assert(ns > 0);
	double env = 96.0;
	const double floor_raw = 96.0, peak_raw = 180.0;
	const double alpha_fall = 100.0 / (600.0 + 100.0); // exponential decay tau=600us
	for (int i = 0; i < 200; i++) ism433_rx_rssi_sample((uint16_t)floor_raw, 100);
	for (int rep = 0; rep < 3; rep++) {
		for (int s = 0; s < ns; s++) {
			int ticks = (syms[s].duration_us + 50) / 100;
			if (ticks < 1) ticks = 1;
			for (int k = 0; k < ticks; k++) {
				if (syms[s].level) env = peak_raw;
				else env += (floor_raw - env) * alpha_fall;
				ism433_rx_rssi_sample((uint16_t)(env + 0.5), 100);
			}
		}
	}
	for (int i = 0; i < 200; i++) {
		env += (floor_raw - env) * alpha_fall;
		ism433_rx_rssi_sample((uint16_t)(env + 0.5), 100);
	}
	ism433_tick(20);
	assert(ism_st.hist_n >= 1);
	assert(ism_st.hist[0].dec_id == ISM_DEC_NEXUS && ism_st.hist[0].id == 239);

	// Blocker recovery: strong burst (raw=200), 20 ms silence, weak Nexus-TH ID 19 (raw=116)
	ism433_clear_history();
	for (int i = 0; i < 300; i++) ism433_rx_rssi_sample(200, 100);
	for (int i = 0; i < 250; i++) ism433_rx_rssi_sample(96, 100);
	uint8_t s2[5] = { 0x13, 0xA0, 0x4D, 0xF4, 0x30 };
	ns = ism433_encode_frame(ISM_DEC_NEXUS, s2, 36, 1000, syms, ISM_MAX_SYMS);
	assert(ns > 0);
	feed_ism_syms_rssi(syms, ns, 3, 96, 116, 100);
	ism433_tick(20);
	assert(ism_st.hist_n >= 1);
	assert(ism_st.hist[0].dec_id == ISM_DEC_NEXUS && ism_st.hist[0].id == 19);
	ism433_leave();
}

static void test_bitbuf_glitch_overflow_and_trailing_bit(void)
{
	ism_pulse_data_t pd;
	memset(&pd, 0, sizeof(pd));
	// 24 short 2-bit glitch rows separated by 4000 us sync gaps
	for (int g = 0; g < 24; g++) {
		pd.pulse[pd.num_pulses] = 500; pd.gap[pd.num_pulses] = 1000; pd.num_pulses++;
		pd.pulse[pd.num_pulses] = 500; pd.gap[pd.num_pulses] = 4000; pd.num_pulses++;
	}
	uint8_t s1[5] = { 0xEF, 0x80, 0x38, 0xF4, 0xE0 };
	// Repeat 1: 36 bits
	for (int i = 0; i < 36; i++) {
		uint8_t bit = (s1[i >> 3] >> (7 - (i & 7))) & 1u;
		pd.pulse[pd.num_pulses] = 500;
		pd.gap[pd.num_pulses] = bit ? 2000 : 1000;
		pd.num_pulses++;
	}
	pd.pulse[pd.num_pulses] = 500; pd.gap[pd.num_pulses] = 4000; pd.num_pulses++;
	// Repeat 2: 37 bits (extra trailing 0 bit)
	for (int i = 0; i < 37; i++) {
		uint8_t bit = (i < 36) ? ((s1[i >> 3] >> (7 - (i & 7))) & 1u) : 0u;
		pd.pulse[pd.num_pulses] = 500;
		pd.gap[pd.num_pulses] = bit ? 2000 : 1000;
		pd.num_pulses++;
	}
	pd.pulse[pd.num_pulses] = 500; pd.gap[pd.num_pulses] = 15000; pd.num_pulses++;
	ism_result_t res;
	assert(ism433_decode_pulses(&pd, ISM_DEC_NEXUS, 0xFFu, 1000, -70, &res) == 1);
	assert(res.id == 239 && res.channel == 1 && res.temp_c_x10 == 56 && res.humidity == 78);
}

static void test_dual_mode_dedup_and_433945_freq(void)
{
	// Mode matrix for ism433_uses_audio_tap / ism433_uses_t3_fast_cap
	ism_st.ch_idx = 0; // OOK
	ism_cfg.fast_cap_en = 0;
	assert(ism433_uses_audio_tap() == 1 && ism433_uses_t3_fast_cap() == 0);
	ism_cfg.fast_cap_en = 1;
	assert(ism433_uses_audio_tap() == 0 && ism433_uses_t3_fast_cap() == 1);
	ism_cfg.fast_cap_en = 2;
	assert(ism433_uses_audio_tap() == 1 && ism433_uses_t3_fast_cap() == 1);
	ism_st.ch_idx = 8; // 2-FSK
	assert(ism433_uses_audio_tap() == 1 && ism433_uses_t3_fast_cap() == 0);

	// Dual mode cross-path deduplication
	ism_cfg.fast_cap_en = 2;
	ism433_enter(0);
	ism433_clear_history();
	ism433_set_freq(433945000u);
	assert(ism_st.freq_hz == 433945000u);
	ism433_select_channel(1); // Nexus
	assert(ism_st.ch_idx == 1 && ism_st.freq_hz == 433945000u);

	uint8_t s1[5] = { 0xEF, 0x80, 0x38, 0xF4, 0xE0 };
	ism_sym_t syms[ISM_MAX_SYMS];
	int ns = ism433_encode_frame(ISM_DEC_NEXUS, s1, 36, 1000, syms, ISM_MAX_SYMS);
	assert(ns > 0);
	feed_ism_syms_pcm(syms, ns, 3, 0);
	feed_ism_syms_rssi(syms, ns, 3, 96, 180, 100);
	ism433_tick(20);
	assert(ism_st.hist_n == 1 && ism_st.hist[0].rx_count == 1);
	ism433_leave();
}

int main(void)
{
	test_channel_table_bw();
	test_433_roundtrips();
	test_ism433_pcm_e2e();
	test_ism_history_ring();
	test_ism_audit_regressions();
	test_ism433_rssi_e2e();
	test_ism433_fsk_noise_and_24k();
	test_ism_bounds_and_glitch();
	test_nexus_user_sensors();
	test_ook_inverted_and_ac_coupled_pcm();
	test_rssi_slow_decay_and_blocker_recovery();
	test_bitbuf_glitch_overflow_and_trailing_bit();
	test_dual_mode_dedup_and_433945_freq();
	printf("ism433_test: all 433 ISM unit + 8kHz PCM + 80us RSSI + 24kHz FSK tests passed!\n");
	return 0;
}
