// SPDX-License-Identifier: GPL-3.0-or-later
// Host PC unit tests for WaveX DM-32 narrowband 400-406 MHz 13-profile Radiosonde RX decoders.
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <math.h>
#include "sonde/sonde.h"
#include "sonde/sonde_int.h"
#include "rs8.h"
#include "fmath.h"

// Minimal stubs for standalone linking without radio.c / rf.c / board.c
void radio_sonde(int on, uint32_t hz, int wide_25k) { (void)on; (void)hz; (void)wide_25k; }
int  rf_nb_rssi_dbm(void) { return -85; }
uint16_t rf_nb_rssi_raw(void) { return 150; }
uint32_t rf_rx_max(void) { return 1300000000u; }
static uint32_t test_now_ms = 1000;
uint32_t millis(void) { return test_now_ms; }

static void test_sonde_rs41(void)
{
	static const uint8_t mask[64] = {
		0x96,0x83,0x3E,0x51,0xB1,0x49,0x08,0x98, 0x32,0x05,0x59,0x0E,0xF9,0x44,0xC6,0x26,
		0x21,0x60,0xC2,0xEA,0x79,0x5D,0x6D,0xA1, 0x54,0x69,0x47,0x0C,0xDC,0xE8,0x5C,0xF1,
		0xF7,0x76,0x82,0x7F,0x07,0x99,0xA2,0x2C, 0x93,0x7C,0x30,0x63,0xF5,0x10,0x2E,0x61,
		0xD0,0xBC,0xB4,0xB6,0x06,0xAA,0xF4,0x23, 0x78,0x6E,0x3B,0xAE,0xBF,0x7B,0x4C,0xC1,
	};
	uint8_t frame[320];
	memset(frame, 0, sizeof(frame));

	// Build 0x79 STATUS subframe at 0x38
	int p = 0x38;
	frame[p++] = 0x79; frame[p++] = 12;
	uint8_t st_pl[12] = { 0x34, 0x12, 'S','4','3','1','0','5','1','2', 29, 0 }; // frame 0x1234, ID S4310512, 2.9V
	memcpy(&frame[p], st_pl, 12); p += 12;
	uint16_t c1 = sonde_crc16_ccitt(st_pl, 12, 0xFFFFu);
	frame[p++] = (uint8_t)(c1 & 0xFFu); frame[p++] = (uint8_t)(c1 >> 8);

	// Build 0x7B GPSPOS subframe (ECEF for ~44.4268 N, 26.1025 E, 1000 m: X=4101285m, Y=2010200m, Z=4443200m)
	frame[p++] = 0x7B; frame[p++] = 19;
	uint8_t gps_pl[19];
	memset(gps_pl, 0, sizeof(gps_pl));
	int32_t x = 410128500, y = 201020000, z = 444320000;
	memcpy(&gps_pl[0], &x, 4); memcpy(&gps_pl[4], &y, 4); memcpy(&gps_pl[8], &z, 4);
	gps_pl[18] = 9; // 9 sats
	memcpy(&frame[p], gps_pl, 19); p += 19;
	uint16_t c2 = sonde_crc16_ccitt(gps_pl, 19, 0xFFFFu);
	frame[p++] = (uint8_t)(c2 & 0xFFu); frame[p++] = (uint8_t)(c2 >> 8);

	for (int i = 0; i < 320; i++) frame[i] ^= mask[i & 63];

	sonde_data_t out;
	assert(sonde_decode_rs41_frame(frame, -98, &out) == 1);
	assert(strcmp(out.id, "S4310512") == 0);
	assert(out.frame_num == 0x1234);
	assert(out.sats == 9);
	assert(out.fix_ok == 1);
	assert(out.crc_ok == 1);
	assert(out.lat_e5 > 4400000 && out.lat_e5 < 4500000);
	assert(out.lon_e5 > 2500000 && out.lon_e5 < 2700000);
}

static uint16_t test_m10_crc(const uint8_t *bytes, int len)
{
	uint16_t cs = 0;
	for (int i = 0; i < len; i++) {
		uint8_t b = bytes[i];
		uint8_t c1 = (uint8_t)(cs & 0xFFu);
		b = (uint8_t)((b >> 1) | ((b & 1u) << 7));
		b ^= (uint8_t)(b >> 2);
		uint8_t t6 = (uint8_t)((b & 1u) ^ ((b >> 2) & 1u) ^ ((b >> 4) & 1u));
		uint8_t t7 = (uint8_t)(((b >> 1) & 1u) ^ ((b >> 3) & 1u) ^ ((b >> 5) & 1u));
		uint8_t t = (uint8_t)((b & 0x3Fu) | (t6 << 6) | (t7 << 7));
		uint8_t s_hi = (uint8_t)((cs >> 8) << 1);
		if (c1 & 0x80u) s_hi |= 1u;
		uint8_t s_lo = (uint8_t)((c1 << 1) ^ t);
		if (cs & 0x8000u) s_lo ^= 1u;
		cs = (uint16_t)(((uint16_t)s_hi << 8) | s_lo);
	}
	return cs;
}

static void test_sonde_m10(void)
{
	uint8_t f[101];
	memset(f, 0, sizeof(f));
	f[0] = 0x64u; f[1] = 0x9Fu; f[2] = 0x20u;
	// Lat = 45.0 deg -> 45 * 2^32 / 360 = 0x20000000
	f[14] = 0x20; f[15] = 0x00; f[16] = 0x00; f[17] = 0x00;
	// Lon = 22.5 deg -> 22.5 * 2^32 / 360 = 0x10000000
	f[18] = 0x10; f[19] = 0x00; f[20] = 0x00; f[21] = 0x00;
	int32_t alt_mm = 12345000;
	f[22] = (uint8_t)(alt_mm >> 24); f[23] = (uint8_t)(alt_mm >> 16);
	f[24] = (uint8_t)(alt_mm >> 8);  f[25] = (uint8_t)alt_mm;
	f[28] = 0x01; f[29] = 0x2C; // frame 300
	f[30] = 10;                 // 10 sats
	f[95] = 0x01; f[96] = 0xE2; f[97] = 0x40; // serial 123456

	uint16_t c = test_m10_crc(f + 1, 98);
	f[99] = (uint8_t)(c >> 8);
	f[100] = (uint8_t)(c & 0xFFu);

	sonde_data_t out;
	assert(sonde_decode_m10_frame(f, -94, &out) == 1);
	assert(strcmp(out.id, "M10-123456") == 0);
	assert(out.lat_e5 == 4500000);
	assert(out.lon_e5 == 2250000);
	assert(out.alt_m == 12345);
	assert(out.sats == 10);
	assert(out.crc_ok == 1);

	// Corrupt 1 bit -> CRC must fail
	f[50] ^= 0x01u;
	assert(sonde_decode_m10_frame(f, -94, &out) == 0);
}

static void test_sonde_profiles_audit(void)
{
	for (int i = 0; i < SONDE_COUNT; i++) {
		assert(sonde_profiles[i].def_hz >= 400000000u && sonde_profiles[i].def_hz <= 406000000u);
		if (i == SONDE_M10 || i == SONDE_M20) assert(sonde_profiles[i].wide_25k == 1);
		else assert(sonde_profiles[i].wide_25k == 0);
	}
}

static uint8_t dfm_hamming_enc(uint8_t nib)
{
	static const uint8_t g_par[4] = { 0x0E, 0x0D, 0x0B, 0x07 };
	uint8_t d = (uint8_t)(nib & 0x0Fu), p = 0;
	for (int c = 0; c < 4; c++) {
		uint8_t v = (uint8_t)(d & g_par[c]), bit = 0;
		for (int b = 0; b < 4; b++) bit ^= (uint8_t)((v >> b) & 1u);
		p = (uint8_t)((p << 1) | bit);
	}
	return (uint8_t)((d << 4) | p);
}

static void dfm_interleave(const uint8_t *nib, int n_cw, uint8_t *out, int flip_cw)
{
	memset(out, 0, (size_t)n_cw);
	for (int c = 0; c < n_cw; c++) {
		uint8_t cw = dfm_hamming_enc(nib[c]);
		if (c == flip_cw) cw ^= 0x04u; // inject 1-bit error
		for (int b = 0; b < 8; b++) {
			int bit_idx = b * n_cw + c;
			if ((cw >> (7 - b)) & 1u) out[bit_idx >> 3] |= (uint8_t)(0x80u >> (bit_idx & 7));
		}
	}
}

static void test_sonde_dfm_and_all(void)
{
	sonde_data_t out;

	// 1. Graw DFM17 (with 1-bit FEC correction)
	{
		uint8_t frame[33];
		uint8_t conf[7] = { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0xD }; // DFM17, serial 0x12345
		uint8_t dat1[13] = { 0x1, 0xA, 0x9, 0x3, 0x0, 0xD, 0x0, 0x0, 0x0, 0x5, 0xD, 0xC, 0x2 }; // lat
		uint8_t dat2[13] = { 0x0, 0x0, 0x0, 0x1, 0xE, 0x2, 0x4, 0x0, 0x0, 0x1, 0xF, 0x4, 0x4 }; // alt = 0x1E240/100 = 1234 m
		dfm_interleave(conf, 7, &frame[0], 2);
		dfm_interleave(dat1, 13, &frame[7], 5);
		dfm_interleave(dat2, 13, &frame[20], -1);
		assert(sonde_decode_dfm_frame(frame, -92, &out) == 1);
		assert(strcmp(out.subtype, "DFM17") == 0);
		assert(out.alt_m == 1234);
		assert(out.crc_ok == 1);
	}

	// 2. Meteomodem M20
	{
		uint8_t m20[70];
		memset(m20, 0, sizeof(m20));
		m20[0] = 0x45u; m20[1] = 0x20u;
		m20[2] = 0x2Au; m20[3] = 0x00u; // frame 42
		int32_t lat = 44500000, lon = 26100000, alt = 8500000;
		memcpy(&m20[28], &lat, 4); memcpy(&m20[32], &lon, 4); memcpy(&m20[36], &alt, 4);
		m20[46] = 8;
		m20[65] = 0x01; m20[66] = 0x86; m20[67] = 0xA0; // 100000
		uint16_t c = test_m10_crc(m20 + 1, 67);
		m20[68] = (uint8_t)(c >> 8); m20[69] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_m20_frame(m20, -90, &out) == 1);
		assert(strcmp(out.subtype, "M20") == 0);
		assert(out.lat_e5 == 4450000);
		assert(out.alt_m == 8500);
		assert(out.crc_ok == 1);
	}

	// 3. InterMet iMet-4 (PTU packet)
	{
		uint8_t ptu[17];
		memset(ptu, 0, sizeof(ptu));
		ptu[0] = 0x01u; ptu[1] = 0x01u;
		ptu[2] = 10; ptu[3] = 0; // frame 10
		ptu[4] = 0x50; ptu[5] = 0xC3; ptu[6] = 0x00; // 50000 Pa = 500.0 hPa
		int16_t tc = -1520; memcpy(&ptu[7], &tc, 2); // -15.2 C
		uint16_t rh = 4500; memcpy(&ptu[9], &rh, 2); // 45 %
		uint16_t c = sonde_crc16_ccitt(ptu, 15, 0xFFFFu);
		ptu[15] = (uint8_t)(c >> 8); ptu[16] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_imet4_pkt(ptu, 17, -95, &out) == 1);
		assert(out.temp_c_x10 == -152);
		assert(out.humidity == 45);
		assert(out.pressure_x10 == 5000);
	}

	// 4. Lockheed Martin LMS6-403 (RS(255,223) with 4 byte errors injected)
	{
		uint8_t blk[255];
		memset(blk, 0, sizeof(blk));
		blk[4] = 0x00; blk[5] = 0x7Bu; // frame 123
		blk[9] = 99;
		blk[10] = 0x1A; blk[11] = 0x6F; blk[12] = 0x3C; blk[13] = 0x80; // lat
		blk[18] = 0x00; blk[19] = 0x4C; blk[20] = 0x4B; blk[21] = 0x40; // 5000 m
		uint16_t c = sonde_crc16_ccitt(&blk[4], 217, 0xFFFFu);
		blk[221] = (uint8_t)(c >> 8); blk[222] = (uint8_t)(c & 0xFFu);
		encode_rs_8(blk, &blk[223], 0);
		blk[10] ^= 0xAAu; blk[50] ^= 0x55u; blk[100] ^= 0x33u; blk[200] ^= 0x77u;
		assert(sonde_decode_lms6_frame(blk, -96, &out) == 1);
		assert(strcmp(out.subtype, "LMS6-403") == 0);
		assert(out.frame_num == 123);
		assert(out.alt_m == 5000);
		assert(out.crc_ok == 1);
	}

	// 5. MRZ, WxR-301, MTS01, CF-06, SRS-C50, iMet-54 CRC verification
	{
		uint8_t f64[64]; memset(f64, 0, sizeof(f64));
		f64[0] = 0x24; f64[1] = 0x24; f64[2] = 5;
		uint16_t c = sonde_crc16_ccitt(f64, 62, 0xFFFFu);
		f64[62] = (uint8_t)(c >> 8); f64[63] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_imet54_frame(f64, -93, &out) == 1);

		uint8_t f47[47]; memset(f47, 0, sizeof(f47));
		c = sonde_crc16_ccitt(f47, 45, 0xFFFFu);
		f47[45] = (uint8_t)(c >> 8); f47[46] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_mrz_frame(f47, -93, &out) == 1);

		uint8_t f48[48]; memset(f48, 0, sizeof(f48));
		c = sonde_crc16_ccitt(f48, 46, 0xFFFFu);
		f48[46] = (uint8_t)(c >> 8); f48[47] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_wxr301_frame(f48, -93, &out) == 1);
		assert(sonde_decode_cf06_frame(f48, -93, &out) == 1);

		uint8_t f42[42]; memset(f42, 0, sizeof(f42));
		c = sonde_crc16_ccitt(f42, 40, 0xFFFFu);
		f42[40] = (uint8_t)(c >> 8); f42[41] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_mts01_frame(f42, -93, &out) == 1);

		uint8_t f44[44]; memset(f44, 0, sizeof(f44));
		c = sonde_crc16_ccitt(f44, 42, 0xFFFFu);
		f44[42] = (uint8_t)(c >> 8); f44[43] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_srsc50_frame(f44, -93, &out) == 1);
	}
}

static void feed_sonde_96k(const float *a, int n96, double rate_scale)
{
	int16_t blk[80]; int nblk = 0;
	for (double pos = 0.0; pos < (double)n96; pos += 12.0 * rate_scale) {
		int idx = (int)pos;
		if (idx >= n96) break;
		blk[nblk++] = (int16_t)a[idx];
		if (nblk == 80) { sonde_rx_samples(blk, nblk); nblk = 0; sonde_tick(10); }
	}
	if (nblk) sonde_rx_samples(blk, nblk);
	sonde_tick(100);
}

static void test_sonde_pcm_e2e(void)
{
	static float a[120000], c[120000];
	// 1. RS41 @ 403.000 MHz (nominal + +300 ppm clock offset + partial-frame GPS persistence)
	{
		static const uint8_t mask[64] = {
			0x96,0x83,0x3E,0x51,0xB1,0x49,0x08,0x98, 0x32,0x05,0x59,0x0E,0xF9,0x44,0xC6,0x26,
			0x21,0x60,0xC2,0xEA,0x79,0x5D,0x6D,0xA1, 0x54,0x69,0x47,0x0C,0xDC,0xE8,0x5C,0xF1,
			0xF7,0x76,0x82,0x7F,0x07,0x99,0xA2,0x2C, 0x93,0x7C,0x30,0x63,0xF5,0x10,0x2E,0x61,
			0xD0,0xBC,0xB4,0xB6,0x06,0xAA,0xF4,0x23, 0x78,0x6E,0x3B,0xAE,0xBF,0x7B,0x4C,0xC1,
		};
		static const uint8_t sync[8] = { 0x10,0xB6,0xCA,0x11,0x22,0x96,0x12,0xF8 };
		uint8_t frame[320]; memset(frame, 0, sizeof(frame));
		int p = 0x38;
		frame[p++] = 0x79; frame[p++] = 12;
		uint8_t st[12] = { 0x34, 0x12, 'S','4','3','1','0','5','1','2', 29, 0 };
		memcpy(&frame[p], st, 12); p += 12;
		uint16_t c1 = sonde_crc16_ccitt(st, 12, 0xFFFFu);
		frame[p++] = (uint8_t)(c1 & 0xFFu); frame[p++] = (uint8_t)(c1 >> 8);
		frame[p++] = 0x7B; frame[p++] = 19;
		uint8_t gp[19]; memset(gp, 0, sizeof(gp));
		int32_t x = 410128500, y = 201020000, z = 444320000;
		memcpy(&gp[0], &x, 4); memcpy(&gp[4], &y, 4); memcpy(&gp[8], &z, 4);
		gp[18] = 9;
		memcpy(&frame[p], gp, 19); p += 19;
		uint16_t c2 = sonde_crc16_ccitt(gp, 19, 0xFFFFu);
		frame[p++] = (uint8_t)(c2 & 0xFFu); frame[p++] = (uint8_t)(c2 >> 8);
		for (int i = 0; i < 320; i++) frame[i] ^= mask[i & 63];
		memcpy(frame, sync, 8);

		uint8_t bits[320 * 8 + 200]; int nb = 0;
		for (int i = 0; i < 120; i++) bits[nb++] = (uint8_t)(i & 1);
		for (int i = 0; i < 320; i++) for (int b = 0; b < 8; b++) bits[nb++] = (frame[i] >> b) & 1u;
		for (int i = 0; i < 40; i++) bits[nb++] = (uint8_t)(i & 1);
		int up = 20, n96 = nb * up;
		for (int i = 0; i < n96; i++) a[i] = bits[i / up] ? 4000.0f : -4000.0f;
		for (int pass = 0; pass < 3; pass++) {
			float acc = 0;
			for (int i = 0; i < n96; i++) { acc += a[i]; if (i >= up) acc -= a[i - up]; c[i] = acc / up; }
			memcpy(a, c, sizeof(float) * (size_t)n96);
		}
		sonde_enter(SONDE_RS41, 403000000u);
		sonde_set_type(SONDE_RS41);
		feed_sonde_96k(a, n96, 1.0003); // +300 ppm clock offset
		assert(sonde_st.frames_ok >= 1);
		assert(strcmp(sonde_st.cur.id, "S4310512") == 0);
		assert(sonde_st.cur.fix_ok == 1);
		int32_t saved_lat = sonde_st.cur.lat_e5;

		// Feed partial frame (corrupt 0x7B CRC) and verify GPS fix persists
		frame[p - 1] ^= 0xFFu;
		nb = 0;
		for (int i = 0; i < 120; i++) bits[nb++] = (uint8_t)(i & 1);
		for (int i = 0; i < 320; i++) for (int b = 0; b < 8; b++) bits[nb++] = (frame[i] >> b) & 1u;
		for (int i = 0; i < 40; i++) bits[nb++] = (uint8_t)(i & 1);
		for (int i = 0; i < n96; i++) a[i] = bits[i / up] ? 4000.0f : -4000.0f;
		for (int pass = 0; pass < 3; pass++) {
			float acc = 0;
			for (int i = 0; i < n96; i++) { acc += a[i]; if (i >= up) acc -= a[i - up]; c[i] = acc / up; }
			memcpy(a, c, sizeof(float) * (size_t)n96);
		}
		feed_sonde_96k(a, n96, 1.0);
		assert(sonde_st.frames_ok >= 2);
		assert(sonde_st.cur.fix_ok == 1);
		assert(sonde_st.cur.lat_e5 == saved_lat);
	}

	// 2. M10 @ 403.000 MHz via 24 kHz push
	{
		uint8_t f[101]; memset(f, 0, sizeof(f));
		f[0] = 0x64u; f[1] = 0x9Fu; f[2] = 0x20u;
		f[14] = 0x20; f[18] = 0x10;
		int32_t alt_mm = 12345000;
		f[22] = (uint8_t)(alt_mm >> 24); f[23] = (uint8_t)(alt_mm >> 16);
		f[24] = (uint8_t)(alt_mm >> 8);  f[25] = (uint8_t)alt_mm;
		f[28] = 0x01; f[29] = 0x2C; f[30] = 10;
		f[95] = 0x01; f[96] = 0xE2; f[97] = 0x40;
		uint16_t cs = test_m10_crc(f + 1, 98);
		f[99] = (uint8_t)(cs >> 8); f[100] = (uint8_t)(cs & 0xFFu);

		int n96 = 0;
		for (int i = 0; i < 64; i++) {
			for (int k = 0; k < 10; k++) a[n96++] = (i & 1) ? 4000.0f : -4000.0f;
			for (int k = 0; k < 10; k++) a[n96++] = (i & 1) ? -4000.0f : 4000.0f;
		}
		for (int i = 0; i < 101; i++) for (int b = 7; b >= 0; b--) {
			int bit = (f[i] >> b) & 1;
			for (int k = 0; k < 10; k++) a[n96++] = bit ? 4000.0f : -4000.0f;
			for (int k = 0; k < 10; k++) a[n96++] = bit ? -4000.0f : 4000.0f;
		}
		for (int k = 0; k < 400; k++) a[n96++] = 0.0f;
		for (int pass = 0; pass < 2; pass++) {
			float acc = 0;
			for (int i = 0; i < n96; i++) { acc += a[i]; if (i >= 8) acc -= a[i - 8]; c[i] = acc / 8.0f; }
			memcpy(a, c, sizeof(float) * (size_t)n96);
		}
		sonde_set_type(SONDE_M10);
		{
			sonde_ws_t *ws = sonde_ws();
			int cnt = 0;
			for (int i = 0; i < n96; i += 4) {
				ws->ring[ws->wr & (SONDE_RING_N - 1u)] = (int16_t)a[i];
				ws->wr++;
				sonde_modem_push(ws);
				if (++cnt >= 240) { cnt = 0; sonde_tick(10); }
			}
			sonde_tick(100);
		}
		assert(sonde_st.frames_ok >= 1);
		assert(strcmp(sonde_st.cur.id, "M10-123456") == 0);
		assert(sonde_st.cur.alt_m == 12345);
	}

	// 3. DFM17 @ 403.000 MHz via 8 kHz PCM
	{
		uint8_t fr[2][33];
		uint8_t conf[7] = { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0xD };
		uint8_t d_lat[13] = { 0x1,0xA,0x7,0xA,0xF,0xD,0xE,0x0, 0x0,0x5,0xD,0xC, 0x2 };
		uint8_t d_lon[13] = { 0x0,0xF,0x8,0xE,0xE,0xC,0xE,0x8, 0x0,0x0,0x0,0x0, 0x3 };
		uint8_t d_alt[13] = { 0x0,0x0,0x0,0xE,0xF,0x4,0x2,0x0, 0x0,0x1,0xC,0x2, 0x4 };
		dfm_interleave(conf, 7, &fr[0][0], -1); dfm_interleave(d_lat, 13, &fr[0][7], -1); dfm_interleave(d_alt, 13, &fr[0][20], -1);
		dfm_interleave(conf, 7, &fr[1][0], -1); dfm_interleave(d_lon, 13, &fr[1][7], -1); dfm_interleave(d_alt, 13, &fr[1][20], -1);
		int n96 = 0; double pos = 0.0;
		for (int fi = 0; fi < 2; fi++) {
			uint8_t pkt[35]; pkt[0] = 0x45u; pkt[1] = 0xCFu; memcpy(&pkt[2], fr[fi], 33);
			for (int i = 0; i < 32; i++) {
				int bit = i & 1;
				for (int h = 0; h < 2; h++) {
					pos += 19.2; int cnt = (int)pos; pos -= cnt;
					float v = (bit ^ h) ? 4000.0f : -4000.0f;
					for (int k = 0; k < cnt; k++) a[n96++] = v;
				}
			}
			for (int i = 0; i < 35; i++) for (int b = 7; b >= 0; b--) {
				int bit = (pkt[i] >> b) & 1;
				for (int h = 0; h < 2; h++) {
					pos += 19.2; int cnt = (int)pos; pos -= cnt;
					float v = (bit ^ h) ? 4000.0f : -4000.0f;
					for (int k = 0; k < cnt; k++) a[n96++] = v;
				}
			}
		}
		for (int k = 0; k < 400; k++) a[n96++] = 0.0f;
		for (int pass = 0; pass < 2; pass++) {
			float acc = 0;
			for (int i = 0; i < n96; i++) { acc += a[i]; if (i >= 12) acc -= a[i - 12]; c[i] = acc / 12.0f; }
			memcpy(a, c, sizeof(float) * (size_t)n96);
		}
		sonde_set_type(SONDE_DFM);
		feed_sonde_96k(a, n96, 1.0);
		assert(sonde_st.frames_ok >= 2);
		assert(strcmp(sonde_st.cur.subtype, "DFM17") == 0);
		assert(sonde_st.cur.fix_ok == 1);
		assert(sonde_st.cur.frame_num >= 2);
	}

	// 4. iMet-4 @ 403.000 MHz via 8 kHz Bell 202 AFSK (GPS + PTU persistence)
	{
		uint8_t gps_p[19]; memset(gps_p, 0, sizeof(gps_p));
		gps_p[0] = 0x01; gps_p[1] = 0x02;
		float fla = 44.42680f, flo = 26.10250f;
		memcpy(&gps_p[2], &fla, 4); memcpy(&gps_p[6], &flo, 4);
		uint16_t alt_u = 5500 + 5000; memcpy(&gps_p[10], &alt_u, 2);
		gps_p[12] = 9;
		uint16_t cg = sonde_crc16_ccitt(gps_p, 17, 0xFFFFu);
		gps_p[17] = (uint8_t)(cg >> 8); gps_p[18] = (uint8_t)(cg & 0xFFu);

		uint8_t ptu_p[17]; memset(ptu_p, 0, sizeof(ptu_p));
		ptu_p[0] = 0x01; ptu_p[1] = 0x01; ptu_p[2] = 10; ptu_p[3] = 0;
		ptu_p[4] = 0x50; ptu_p[5] = 0xC3; ptu_p[6] = 0x00;
		int16_t tc = -1520; memcpy(&ptu_p[7], &tc, 2);
		uint16_t rh = 4500; memcpy(&ptu_p[9], &rh, 2);
		uint16_t cp = sonde_crc16_ccitt(ptu_p, 15, 0xFFFFu);
		ptu_p[15] = (uint8_t)(cp >> 8); ptu_p[16] = (uint8_t)(cp & 0xFFu);

		uint8_t stream[36]; memcpy(stream, gps_p, 19); memcpy(stream + 19, ptu_p, 17);
		sonde_set_type(SONDE_IMET4);
		double ph = 0.0, spb = 8000.0 / 1200.0, acc = 0.0;
		int16_t blk[80]; int nblk = 0;
		for (int i = 0; i < 160; i++) {
			ph += 2.0 * M_PI_D * 1200.0 / 8000.0;
			blk[nblk++] = (int16_t)(8000.0 * sin(ph));
			if (nblk == 80) { sonde_rx_samples(blk, nblk); nblk = 0; sonde_tick(10); }
		}
		for (int bi = 0; bi < 36; bi++) {
			uint8_t b = stream[bi];
			for (int k = 0; k < 10; k++) {
				int bit = (k == 0) ? 0 : (k == 9) ? 1 : ((b >> (k - 1)) & 1);
				double f_hz = bit ? 1200.0 : 2200.0;
				acc += spb; int ns = (int)acc; acc -= ns;
				for (int s = 0; s < ns; s++) {
					ph += 2.0 * M_PI_D * f_hz / 8000.0;
					blk[nblk++] = (int16_t)(8000.0 * sin(ph));
					if (nblk == 80) { sonde_rx_samples(blk, nblk); nblk = 0; sonde_tick(10); }
				}
			}
		}
		if (nblk) sonde_rx_samples(blk, nblk);
		sonde_tick(100);
		assert(sonde_st.frames_ok >= 2);
		assert(sonde_st.cur.fix_ok == 1);
		assert(sonde_st.cur.alt_m == 5500);
		assert(sonde_st.cur.temp_c_x10 == -152);
		assert(sonde_st.cur.humidity == 45);
		assert(sonde_st.cur.pressure_x10 == 5000);
	}
	sonde_leave();
}

static void test_sonde_history_ring(void)
{
	static float a[120000], c[120000];
	static const uint8_t mask[64] = {
		0x96,0x83,0x3E,0x51,0xB1,0x49,0x08,0x98, 0x32,0x05,0x59,0x0E,0xF9,0x44,0xC6,0x26,
		0x21,0x60,0xC2,0xEA,0x79,0x5D,0x6D,0xA1, 0x54,0x69,0x47,0x0C,0xDC,0xE8,0x5C,0xF1,
		0xF7,0x76,0x82,0x7F,0x07,0x99,0xA2,0x2C, 0x93,0x7C,0x30,0x63,0xF5,0x10,0x2E,0x61,
		0xD0,0xBC,0xB4,0xB6,0x06,0xAA,0xF4,0x23, 0x78,0x6E,0x3B,0xAE,0xBF,0x7B,0x4C,0xC1,
	};
	static const uint8_t sync[8] = { 0x10,0xB6,0xCA,0x11,0x22,0x96,0x12,0xF8 };

	sonde_clear_history();
	assert(sonde_st.hist_n == 0);
	sonde_enter(SONDE_RS41, 403000000u);
	test_now_ms = 20000;

	// Inject 12 distinct RS41 sonde serials spaced 6000ms apart
	for (int s = 1; s <= 12; s++) {
		uint8_t frame[320]; memset(frame, 0, sizeof(frame));
		int p = 0x38;
		frame[p++] = 0x79; frame[p++] = 12;
		uint8_t st[12] = { (uint8_t)s, 0, 'S','4','3','1','0','5','0','0', 29, 0 };
		st[8] = (uint8_t)('0' + (s / 10));
		st[9] = (uint8_t)('0' + (s % 10));
		memcpy(&frame[p], st, 12); p += 12;
		uint16_t c1 = sonde_crc16_ccitt(st, 12, 0xFFFFu);
		frame[p++] = (uint8_t)(c1 & 0xFFu); frame[p++] = (uint8_t)(c1 >> 8);
		for (int i = 0; i < 320; i++) frame[i] ^= mask[i & 63];
		memcpy(frame, sync, 8);

		uint8_t bits[320 * 8 + 200]; int nb = 0;
		for (int i = 0; i < 120; i++) bits[nb++] = (uint8_t)(i & 1);
		for (int i = 0; i < 320; i++) for (int b = 0; b < 8; b++) bits[nb++] = (frame[i] >> b) & 1u;
		for (int i = 0; i < 40; i++) bits[nb++] = (uint8_t)(i & 1);
		int up = 20, n96 = nb * up;
		for (int i = 0; i < n96; i++) a[i] = bits[i / up] ? 4000.0f : -4000.0f;
		for (int pass = 0; pass < 3; pass++) {
			float acc = 0;
			for (int i = 0; i < n96; i++) { acc += a[i]; if (i >= 18) acc -= a[i - 18]; c[i] = acc / 18.0f; }
			memcpy(a, c, sizeof(float) * (size_t)n96);
		}
		test_now_ms += 6000;
		feed_sonde_96k(a, n96, 1.0);
	}
	assert(sonde_st.hist_n == 10);
	assert(strcmp(sonde_st.hist[0].id, "S4310512") == 0);
	assert(strcmp(sonde_st.hist[9].id, "S4310503") == 0);
	assert(sonde_st.hist[0].freq_hz == 403000000u);

	// Rapid frame within 5000ms merges into hist[0] and increments rx_count
	test_now_ms += 1000;
	feed_sonde_96k(a, (320 * 8 + 160) * 20, 1.0);
	assert(sonde_st.hist_n == 10);
	assert(strcmp(sonde_st.hist[0].id, "S4310512") == 0);
	assert(sonde_st.hist[0].rx_count == 2);

	// Switching sonde type preserves history
	sonde_set_type(SONDE_M10);
	assert(sonde_st.hist_n == 10);

	sonde_clear_history();
	assert(sonde_st.hist_n == 0);
	sonde_leave();
}

static void test_sonde_audit_regressions(void)
{
	// 1. iMet-4 float decoder must reject NaN, Inf, and out-of-range exponents without UB/overflow
	uint8_t pkt[19];
	memset(pkt, 0, sizeof(pkt));
	pkt[0] = 0x01; pkt[1] = 0x02;
	uint32_t bad_nan = 0x7FC00000u, bad_inf = 0x7F800000u;
	memcpy(&pkt[2], &bad_nan, 4);
	memcpy(&pkt[6], &bad_inf, 4);
	uint16_t c = sonde_crc16_ccitt(pkt, 17, 0xFFFFu);
	pkt[17] = (uint8_t)(c >> 8); pkt[18] = (uint8_t)(c & 0xFFu);
	sonde_data_t sd;
	assert(sonde_decode_imet4_pkt(pkt, 19, -90, &sd) == 1);
	assert(sd.lat_e5 == 0 && sd.lon_e5 == 0 && sd.fix_ok == 0);

	float huge_f = 1e7f;
	memcpy(&pkt[2], &huge_f, 4);
	memcpy(&pkt[6], &huge_f, 4);
	c = sonde_crc16_ccitt(pkt, 17, 0xFFFFu);
	pkt[17] = (uint8_t)(c >> 8); pkt[18] = (uint8_t)(c & 0xFFu);
	assert(sonde_decode_imet4_pkt(pkt, 19, -90, &sd) == 1);
	assert(sd.lat_e5 == 0 && sd.lon_e5 == 0 && sd.fix_ok == 0);

	// 2. dvmem lifecycle on enter / leave
	sonde_enter(SONDE_RS41, 403000000u);
	assert(sonde_st.active == 1 && dvmem_owner == DV_SONDE);
	sonde_leave();
	assert(sonde_st.active == 0 && dvmem_owner == DV_NONE);

	// 3. DFM all-zero and all-0xFF Hamming(8,4) false-positive rejection
	uint8_t bad_dfm[33];
	memset(bad_dfm, 0x00, sizeof(bad_dfm));
	assert(sonde_decode_dfm_frame(bad_dfm, -105, &sd) == 0);
	memset(bad_dfm, 0xFF, sizeof(bad_dfm));
	assert(sonde_decode_dfm_frame(bad_dfm, -105, &sd) == 0);

	// 4. Low-level silence/noise rejection across demodulators (no false syncs)
	static const sonde_type_t noise_types[] = {
		SONDE_DFM, SONDE_IMET4, SONDE_IMET54, SONDE_MRZ, SONDE_MTS01
	};
	int16_t low_noise[80];
	uint32_t rng = 0x55AA1234u;
	for (unsigned ti = 0; ti < sizeof(noise_types) / sizeof(noise_types[0]); ti++) {
		sonde_enter(noise_types[ti], 403000000u);
		sonde_clear_history();
		for (int blk = 0; blk < 20; blk++) {
			for (int i = 0; i < 80; i++) {
				rng = rng * 1664525u + 1013904223u;
				low_noise[i] = (int16_t)(((int32_t)(rng >> 16) % 101) - 50);
			}
			sonde_rx_samples(low_noise, 80);
			sonde_tick(10);
		}
		assert(sonde_st.syncs == 0 && sonde_st.frames_ok == 0);
		sonde_leave();
	}
}

static void test_sonde_bounds_and_ownership(void)
{
	sonde_data_t out;

	// 1. RS92 subframe length byte >= 128 must not wrap uint8_t
	uint8_t rs92[240];
	memset(rs92, 0, sizeof(rs92));
	rs92[6] = 0x65u;
	rs92[7] = 0xFFu; // 255 * 2 = 510 > 240
	assert(sonde_decode_rs92_frame(rs92, -95, &out) == 0);

	// 2. M10 and M20 extreme velocities (-32768) must not overflow signed int32_t
	{
		uint8_t m10[101];
		memset(m10, 0, sizeof(m10));
		m10[0] = 0x64u;
		m10[4] = 0x80u; m10[5] = 0x00u; // ve = -32768
		m10[6] = 0x80u; m10[7] = 0x00u; // vn = -32768
		uint16_t c = test_m10_crc(m10 + 1, 98);
		m10[99] = (uint8_t)(c >> 8); m10[100] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_m10_frame(m10, -90, &out) == 1);
	}
	{
		uint8_t m20[70];
		memset(m20, 0, sizeof(m20));
		m20[0] = 0x45u; m20[1] = 0x20u;
		m20[40] = 0x00u; m20[41] = 0x80u; // ve = -32768 LE
		m20[42] = 0x00u; m20[43] = 0x80u; // vn = -32768 LE
		uint16_t c = test_m10_crc(m20 + 1, 67);
		m20[68] = (uint8_t)(c >> 8); m20[69] = (uint8_t)(c & 0xFFu);
		assert(sonde_decode_m20_frame(m20, -90, &out) == 1);
	}

	// 3. Enter/leave ownership symmetry
	sonde_enter(SONDE_RS41, 403000000u);
	assert(dvmem_owner == DV_SONDE);
	sonde_leave();
	assert(dvmem_owner == DV_NONE);
}

int main(void)
{
	test_sonde_profiles_audit();
	test_sonde_rs41();
	test_sonde_m10();
	test_sonde_dfm_and_all();
	test_sonde_pcm_e2e();
	test_sonde_history_ring();
	test_sonde_audit_regressions();
	test_sonde_bounds_and_ownership();
	printf("sonde_test: all 13-profile 400-406 MHz Radiosonde unit + 8kHz PCM E2E tests passed!\n");
	return 0;
}
