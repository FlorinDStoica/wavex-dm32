// SPDX-License-Identifier: GPL-3.0-or-later
// Host PC unit tests for WaveX DM-32 narrowband ISM433 (OOK/ASK/2-FSK RX & TX).
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "ism/ism433.h"
#include "ism/ism433_bits.h"
#include "dvmem.h"

// Minimal stubs for standalone linking without radio.c / rf.c / board.c
void radio_ism433(int on, uint32_t hz, int is_fsk) { (void)on; (void)hz; (void)is_fsk; }
int  rf_ism_tx_begin(uint32_t hz, int is_fsk, int power, uint16_t dev_hz) { (void)hz; (void)is_fsk; (void)power; (void)dev_hz; return 0; }
void rf_ism_tx_ook(int mark) { (void)mark; }
void rf_ism_tx_fsk(int high) { (void)high; }
void rf_ism_tx_end(void) {}
int  rf_ism_rssi_dbm(void) { return -85; }
uint16_t rf_ism_rssi_raw(void) { return 150; }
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

	// 2. dvmem lifecycle on enter / leave
	ism433_enter(0);
	assert(ism_st.active == 1 && dvmem_owner == DV_ISM433);
	ism433_leave();
	assert(ism_st.active == 0 && dvmem_owner == DV_NONE);
}

int main(void)
{
	test_channel_table_bw();
	test_433_roundtrips();
	test_ism433_pcm_e2e();
	test_ism_history_ring();
	test_ism_audit_regressions();
	printf("ism433_test: all 433 ISM unit + 8kHz PCM E2E tests passed!\n");
	return 0;
}
