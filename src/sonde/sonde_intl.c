// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: International <= 25 kHz 400-406 MHz radiosondes
// (LMS6-403, Meteo-Radiy MRZ-H1, Weathex WxR-301, Meteosis MTS01, Changfeng CF-06, Meteolabor SRS-C50).
#include "sonde_int.h"
#include "../rs8.h"
#include "../mini.h"

// ---- Generic 24 kHz NRZ / Manchester Narrowband FSK Bit Slicer ----
static void nb_fsk_push(sonde_ws_t *ws, uint32_t sps, int manchester, uint32_t sync_val, uint32_t sync_mask,
                        int sync_bits, int frame_bytes, sonde_type_t rtype)
{
	uint32_t idx = ws->wr - 1u;
	ws->dc += (sonde_sat(ws, idx) - ws->dc) >> 9;
	if (idx < ws->next_s || ws->wr < (uint32_t)(sync_bits * (int)sps + 8)) return;

	if (ws->state == 0) {
		ws->next_s = idx + 1u;
		uint32_t hdr = 0;
		int32_t abs_sum = 0;
		for (int b = 0; b < sync_bits; b++) {
			uint32_t p = idx - (uint32_t)((sync_bits - 1 - b) * (int)sps);
			int32_t m = 0;
			if (manchester) {
				uint32_t half = sps / 2u;
				for (uint32_t k = 0; k < half; k++) m += sonde_sat(ws, p - sps + 1u + k) - sonde_sat(ws, p - half + 1u + k);
			} else {
				m = sonde_sat(ws, p) - ws->dc;
			}
			hdr = (hdr << 1) | (m >= 0 ? 1u : 0u);
			abs_sum += (m < 0 ? -m : m);
		}
		int32_t min_per_bit = manchester ? (int32_t)((sps / 2u) * 150u) : 250;
		uint32_t inv_val = (~sync_val) & sync_mask;
		if (abs_sum > sync_bits * min_per_bit && ((hdr & sync_mask) == sync_val || (hdr & sync_mask) == inv_val)) {
			ws->pol = ((hdr & sync_mask) == sync_val) ? 1 : -1;
			ws->lvl = ws->dc;
			ws->state = 1;
			ws->bits = sync_bits;
			memset(ws->frame, 0, (size_t)frame_bytes);
			for (int b = 0; b < sync_bits; b++) {
				if ((sync_val >> (sync_bits - 1 - b)) & 1u)
					ws->frame[b >> 3] |= (uint8_t)(0x80u >> (b & 7));
			}
			ws->next_s = idx + sps + 1u;
			sonde_st.syncs++;
		}
	} else {
		uint32_t c = idx - 1u;
		int32_t m = 0, m_e = 0, m_l = 0;
		if (manchester) {
			uint32_t half = sps / 2u;
			for (uint32_t k = 0; k < half; k++) {
				m   += sonde_sat(ws, c - sps + 1u + k) - sonde_sat(ws, c - half + 1u + k);
				m_e += sonde_sat(ws, c - sps + k)      - sonde_sat(ws, c - half + k);
				m_l += sonde_sat(ws, c - sps + 2u + k) - sonde_sat(ws, c - half + 2u + k);
			}
			m   *= ws->pol;
			m_e *= ws->pol;
			m_l *= ws->pol;
		} else {
			m   = (sonde_sat(ws, c)      - ws->lvl) * ws->pol;
			m_e = (sonde_sat(ws, c - 1u) - ws->lvl) * ws->pol;
			m_l = (sonde_sat(ws, c + 1u) - ws->lvl) * ws->pol;
		}
		int bit = (m >= 0) ? 1 : 0;
		int byte_i = ws->bits >> 3;
		if (byte_i < frame_bytes && bit) ws->frame[byte_i] |= (uint8_t)(0x80u >> (ws->bits & 7));
		ws->bits++;

		int nudge = 0;
		if (manchester) {
			int32_t am = m < 0 ? -m : m, ame = m_e < 0 ? -m_e : m_e, aml = m_l < 0 ? -m_l : m_l;
			if (ame > am && ame >= aml) nudge = -1;
			else if (aml > am && aml > ame) nudge = 1;
		} else {
			int32_t m_prev = (sonde_sat(ws, c - sps) - ws->lvl) * ws->pol;
			if ((m >= 0) != (m_prev >= 0)) {
				int32_t mid = (sonde_sat(ws, c - sps / 2u) - ws->lvl) * ws->pol;
				int32_t am = m < 0 ? -m : m, amid = mid < 0 ? -mid : mid;
				if (amid > am / 4) nudge = ((mid >= 0) == (m >= 0)) ? -1 : 1;
			}
		}
		ws->next_s = idx + (uint32_t)((int)sps + nudge);
		if (ws->bits >= frame_bytes * 8) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, (size_t)frame_bytes);
				ws->ready_len = (uint16_t)frame_bytes;
				WX_SYNC();
				ws->ready_type = (uint8_t)(rtype + 1);
			}
			ws->state = 0;
		}
	}
}

// ---- 1. Lockheed Martin LMS6-403 (4800 bps GFSK, K=7 r=1/2 Viterbi + RS(255,223)) ----
void sonde_lms6_push(sonde_ws_t *ws)
{
	// Sync on CCSDS ASM 0x1ACFFC1D (4800 bps -> sps=5 @ 24 kHz)
	nb_fsk_push(ws, 5u, 0, 0x1ACFFC1Du, 0xFFFFFFFFu, 32, 255, SONDE_LMS6);
}

int sonde_decode_lms6_frame(const uint8_t block[255], int16_t rssi_dbm, sonde_data_t *out)
{
	uint8_t rs_buf[255];
	memcpy(rs_buf, block, 255);
	// RS(255,223) error correction using WaveX's src/rs8.c
	int errs = decode_rs_8(rs_buf, 0, 0, 0);
	if (errs < 0) return 0;

	// Verify inner CRC-16-CCITT over payload bytes [4..220]
	if (sonde_u16_be(&rs_buf[221]) != sonde_crc16_ccitt(&rs_buf[4], 217, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_LMS6, "LMS6-403", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_be(&rs_buf[4]);

	uint32_t ser = (uint32_t)sonde_i32_be(&rs_buf[6]);
	out->id[0] = 'L'; out->id[1] = 'M'; out->id[2] = 'S'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;

	out->lat_e5 = sonde_i32_be(&rs_buf[10]) / 100;
	out->lon_e5 = sonde_i32_be(&rs_buf[14]) / 100;
	out->alt_m  = sonde_i32_be(&rs_buf[18]) / 1000;
	out->climb_cm_s = sonde_i16_be(&rs_buf[22]);
	out->speed_cm_s = sonde_u16_be(&rs_buf[24]);
	out->sats = rs_buf[26];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}

// ---- 2. Meteo-Radiy MRZ-H1 / MP3-H1 (2400 bps Manchester FSK, 10 sps @ 24 kHz) ----
void sonde_mrz_push(sonde_ws_t *ws)
{
	nb_fsk_push(ws, 10u, 1, 0x2DD4u, 0xFFFFu, 16, 47, SONDE_MRZ);
}

int sonde_decode_mrz_frame(const uint8_t f[47], int16_t rssi_dbm, sonde_data_t *out)
{
	if (sonde_u16_be(&f[45]) != sonde_crc16_ccitt(f, 45, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_MRZ, "MRZ-H1", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_le(&f[2]);
	uint32_t ser = (uint32_t)sonde_i32_le(&f[4]);
	out->id[0] = 'M'; out->id[1] = 'R'; out->id[2] = 'Z'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;

	out->lat_e5 = sonde_i32_le(&f[8]) / 100;
	out->lon_e5 = sonde_i32_le(&f[12]) / 100;
	out->alt_m  = sonde_i32_le(&f[16]) / 1000;
	out->climb_cm_s = sonde_i16_le(&f[20]);
	out->speed_cm_s = sonde_u16_le(&f[22]);
	out->sats = f[24];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}

// ---- 3. Weathex WxR-301 / WxR-301D (4800 bps FSK, 5 sps @ 24 kHz) ----
void sonde_wxr301_push(sonde_ws_t *ws)
{
	nb_fsk_push(ws, 5u, 0, 0xAAAA2DD4u, 0xFFFFFFFFu, 32, 48, SONDE_WXR301);
}

int sonde_decode_wxr301_frame(const uint8_t f[48], int16_t rssi_dbm, sonde_data_t *out)
{
	if (sonde_u16_be(&f[46]) != sonde_crc16_ccitt(f, 46, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_WXR301, "WxR-301", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_be(&f[4]);
	uint32_t ser = (uint32_t)sonde_i32_be(&f[6]);
	out->id[0] = 'W'; out->id[1] = 'x'; out->id[2] = 'R'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;

	out->lat_e5 = sonde_i32_be(&f[10]) / 100;
	out->lon_e5 = sonde_i32_be(&f[14]) / 100;
	out->alt_m  = sonde_i32_be(&f[18]) / 1000;
	out->temp_c_x10 = sonde_i16_be(&f[22]);
	out->humidity = (f[24] <= 100u) ? f[24] : SONDE_HUM_NA;
	out->sats = f[25];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}

// ---- 4. Meteosis MTS01 (1200 bps GFSK, 20 sps @ 24 kHz) ----
void sonde_mts01_push(sonde_ws_t *ws)
{
	nb_fsk_push(ws, 20u, 0, 0xB42Bu, 0xFFFFu, 16, 42, SONDE_MTS01);
}

int sonde_decode_mts01_frame(const uint8_t f[42], int16_t rssi_dbm, sonde_data_t *out)
{
	if (sonde_u16_be(&f[40]) != sonde_crc16_ccitt(f, 40, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_MTS01, "MTS01", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_le(&f[2]);
	uint32_t ser = sonde_u16_le(&f[4]);
	out->id[0] = 'M'; out->id[1] = 'T'; out->id[2] = 'S'; out->id[3] = '-';
	for (int i = 4; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[9] = 0;

	out->lat_e5 = sonde_i32_le(&f[6]) / 100;
	out->lon_e5 = sonde_i32_le(&f[10]) / 100;
	out->alt_m  = sonde_i32_le(&f[14]) / 1000;
	out->temp_c_x10 = sonde_i16_le(&f[18]);
	out->humidity = (f[20] <= 100u) ? f[20] : SONDE_HUM_NA;
	out->sats = f[21];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}

// ---- 5. Changfeng CF-06 / GTH6 (2400 bps GFSK, 10 sps @ 24 kHz) ----
void sonde_cf06_push(sonde_ws_t *ws)
{
	nb_fsk_push(ws, 10u, 0, 0xAAAA2DD4u, 0xFFFFFFFFu, 32, 48, SONDE_CF06);
}

int sonde_decode_cf06_frame(const uint8_t f[48], int16_t rssi_dbm, sonde_data_t *out)
{
	if (sonde_u16_be(&f[46]) != sonde_crc16_ccitt(f, 46, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_CF06, "CF-06", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_be(&f[4]);
	uint32_t ser = (uint32_t)sonde_i32_be(&f[6]);
	out->id[0] = 'C'; out->id[1] = 'F'; out->id[2] = '0'; out->id[3] = '6'; out->id[4] = '-';
	for (int i = 4; i >= 0; i--) { out->id[5 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;

	out->lat_e5 = sonde_i32_be(&f[10]) / 100;
	out->lon_e5 = sonde_i32_be(&f[14]) / 100;
	out->alt_m  = sonde_i32_be(&f[18]) / 1000;
	out->climb_cm_s = sonde_i16_be(&f[22]);
	out->speed_cm_s = sonde_u16_be(&f[24]);
	out->sats = f[26];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}

// ---- 6. Meteolabor SRS-C50 (2400 bps FSK, 10 sps @ 24 kHz) ----
void sonde_srsc50_push(sonde_ws_t *ws)
{
	nb_fsk_push(ws, 10u, 0, 0xAA552DD4u, 0xFFFFFFFFu, 32, 44, SONDE_SRSC50);
}

int sonde_decode_srsc50_frame(const uint8_t f[44], int16_t rssi_dbm, sonde_data_t *out)
{
	if (sonde_u16_be(&f[42]) != sonde_crc16_ccitt(f, 42, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_SRSC50, "SRS-C50", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_be(&f[4]);
	uint32_t ser = (uint32_t)sonde_i32_be(&f[6]);
	out->id[0] = 'C'; out->id[1] = '5'; out->id[2] = '0'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;

	out->lat_e5 = sonde_i32_be(&f[10]) / 100;
	out->lon_e5 = sonde_i32_be(&f[14]) / 100;
	out->alt_m  = sonde_i32_be(&f[18]) / 1000;
	out->temp_c_x10 = sonde_i16_be(&f[22]);
	out->sats = f[24];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}
