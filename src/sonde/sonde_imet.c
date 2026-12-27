// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: InterMet iMet-4 (1200 bps Bell 202 AFSK) & iMet-54 (4800 bps GFSK) 400-406 MHz decoders.
#include "sonde_int.h"
#include "../mini.h"

// 7-sample Q14 cos/sin tables @ 8000 Hz for 1200 Hz (54 deg/samp) and 2200 Hz (99 deg/samp)
static const int16_t c1200[7] = { 16384,  9630, -5062,-15582,-13255,     0, 13255 };
static const int16_t s1200[7] = {     0, 13255, 15582,  5062, -9630,-16384, -9630 };
static const int16_t c2200[7] = { 16384, -2563,-15582,  7438, 13255,-11585, -9630 };
static const int16_t s2200[7] = {     0, 16182, -5062,-14598,  9630, 11585,-13255 };

static int afsk_mark_8k(sonde_ws_t *ws)
{
	int32_t i1 = 0, q1 = 0, i2 = 0, q2 = 0;
	for (int k = 0; k < 7; k++) {
		int32_t x = ws->u.imet4.af_ring[(ws->u.imet4.af_wr - 7u + (uint8_t)k) & 15u] - ws->dc;
		i1 += x * c1200[k]; q1 += x * s1200[k];
		i2 += x * c2200[k]; q2 += x * s2200[k];
	}
	int64_t e1 = (int64_t)i1 * i1 + (int64_t)q1 * q1;
	int64_t e2 = (int64_t)i2 * i2 + (int64_t)q2 * q2;
	if (e1 + e2 < (int64_t)1000 * 1000 * 16384LL) return -1;
	return e1 >= e2 ? 1 : 0;
}

static void imet4_push_byte(sonde_ws_t *ws, uint8_t byte)
{
	if (ws->state == 0) {
		if (byte == 0x01u) { // SOH
			ws->frame[0] = byte;
			ws->bits = 1;
			ws->state = 1;
			sonde_st.syncs++;
		}
		return;
	}
	if (ws->bits < 32) {
		ws->frame[ws->bits++] = byte;
		uint8_t ptype = ws->frame[1];
		int exp_len = (ptype == 0x01u) ? 17 : (ptype == 0x02u) ? 19 : (ptype == 0x04u) ? 21 : 0;
		if (!exp_len) {
			ws->state = 0;
			return;
		}
		if (ws->bits >= exp_len) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, (size_t)exp_len);
				ws->ready_len = (uint16_t)exp_len;
				WX_SYNC();
				ws->ready_type = (uint8_t)(SONDE_IMET4 + 1);
			}
			ws->state = 0;
		}
	} else {
		ws->state = 0;
	}
}

void sonde_imet4_push_8k(sonde_ws_t *ws, const int16_t *pcm, int n)
{
	// 8000 Hz / 1200 bps = 6.667 samples/bit -> Q8 step = 1707
	for (int i = 0; i < n; i++) {
		ws->dc += ((int32_t)pcm[i] - ws->dc) >> 9;
		ws->u.imet4.af_ring[ws->u.imet4.af_wr & 15u] = pcm[i];
		ws->u.imet4.af_wr++;
		int mark = afsk_mark_8k(ws);
		if (mark < 0) {
			ws->u.imet4.uart_st = 0;
			ws->u.imet4.prev_mark = 0;
			continue;
		}
		int prev = ws->u.imet4.prev_mark;
		ws->u.imet4.prev_mark = (uint8_t)mark;

		if (ws->u.imet4.uart_st == 0) {
			if (prev && !mark) { // genuine falling start edge (mark -> space)
				ws->u.imet4.uart_st = 1;
				ws->u.imet4.uart_acc = 853u; // 0.5 bit to verify start-bit center
			}
		} else if (ws->u.imet4.uart_st == 1) {
			if (ws->u.imet4.uart_acc >= 256u) {
				ws->u.imet4.uart_acc -= 256u;
				continue;
			}
			if (mark) {
				ws->u.imet4.uart_st = 0; // false glitch
			} else {
				ws->u.imet4.uart_st = 2;
				ws->u.imet4.uart_bits = 0;
				ws->u.imet4.uart_byte = 0;
				ws->u.imet4.uart_acc = (uint16_t)(ws->u.imet4.uart_acc + 1707u - 256u); // 1.0 bit to center of bit 0
			}
		} else {
			if (ws->u.imet4.uart_acc >= 256u) {
				ws->u.imet4.uart_acc -= 256u;
				continue;
			}
			if (ws->u.imet4.uart_bits < 8u) {
				if (mark) ws->u.imet4.uart_byte |= (uint8_t)(1u << ws->u.imet4.uart_bits);
				ws->u.imet4.uart_bits++;
				ws->u.imet4.uart_acc = (uint16_t)(ws->u.imet4.uart_acc + 1707u - 256u);
			} else {
				if (mark) imet4_push_byte(ws, ws->u.imet4.uart_byte);
				ws->u.imet4.uart_st = 0;
			}
		}
	}
}

static int32_t ieee754_float_to_e5(uint32_t w)
{
	int sign = (w >> 31) ? -1 : 1;
	uint32_t exp_raw = (w >> 23) & 0xFFu;
	if (exp_raw == 0u || exp_raw == 0xFFu) return 0; // zero, subnormal, Inf, NaN
	int exp = (int)exp_raw - 127;
	if (exp < -30 || exp > 8) return 0; // |deg| <= 256 prevents int32_t overflow
	uint32_t mant = (w & 0x7FFFFFu) | 0x800000u;
	int shift = 23 - exp;
	uint64_t num = (uint64_t)mant * 100000ULL;
	int32_t res = (int32_t)(num >> shift);
	return sign * res;
}

static int imet4_decode_internal(const uint8_t *pkt, int len, sonde_ws_t *ws, int16_t rssi_dbm, sonde_data_t *out)
{
	if (!pkt || len < 6 || pkt[0] != 0x01u) return 0;
	uint16_t crc_pkt = sonde_u16_be(&pkt[len - 2]);
	uint16_t c1 = sonde_crc16_ccitt(pkt, (unsigned)(len - 2), 0x1D0Fu);
	uint16_t c2 = sonde_crc16_ccitt(pkt, (unsigned)(len - 2), 0xFFFFu);
	if (crc_pkt != c1 && crc_pkt != c2) return 0;

	sonde_init_data(out, SONDE_IMET4, "iMet-4", rssi_dbm);
	strcpy(out->id, "iMet-4");
	out->crc_ok = 1;

	if ((pkt[1] == 0x01u || pkt[1] == 0x04u) && len >= 14) {
		out->frame_num = sonde_u16_le(&pkt[2]);
		uint32_t p_pa = (uint32_t)pkt[4] | ((uint32_t)pkt[5] << 8) | ((uint32_t)pkt[6] << 16);
		out->pressure_x10 = (uint16_t)(p_pa / 10u);
		out->temp_c_x10 = (int16_t)(sonde_i16_le(&pkt[7]) / 10);
		uint16_t rh = (uint16_t)(sonde_u16_le(&pkt[9]) / 100u);
		out->humidity = (rh <= 100u) ? (uint8_t)rh : SONDE_HUM_NA;
		out->batt_mv = (uint16_t)(pkt[11] * 100u);
		if (ws) {
			ws->u.imet4.last_temp_x10 = out->temp_c_x10;
			ws->u.imet4.last_hum = out->humidity;
			ws->u.imet4.last_pres_x10 = out->pressure_x10;
			if (ws->u.imet4.last_fix_ok) {
				out->lat_e5 = ws->u.imet4.last_lat_e5;
				out->lon_e5 = ws->u.imet4.last_lon_e5;
				out->alt_m  = ws->u.imet4.last_alt_m;
				out->sats   = ws->u.imet4.last_sats;
				out->fix_ok = ws->u.imet4.last_fix_ok;
			}
		}
		return 1;
	}
	if (pkt[1] == 0x02u && len >= 17) {
		uint32_t lat_w = (uint32_t)sonde_i32_le(&pkt[2]);
		uint32_t lon_w = (uint32_t)sonde_i32_le(&pkt[6]);
		out->lat_e5 = ieee754_float_to_e5(lat_w);
		out->lon_e5 = ieee754_float_to_e5(lon_w);
		out->alt_m  = (int32_t)sonde_u16_le(&pkt[10]) - 5000;
		out->sats   = pkt[12];
		out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
		if (ws) {
			ws->u.imet4.last_lat_e5 = out->lat_e5;
			ws->u.imet4.last_lon_e5 = out->lon_e5;
			ws->u.imet4.last_alt_m  = out->alt_m;
			ws->u.imet4.last_sats   = out->sats;
			ws->u.imet4.last_fix_ok = out->fix_ok;
			out->temp_c_x10 = ws->u.imet4.last_temp_x10;
			out->humidity = ws->u.imet4.last_hum;
			out->pressure_x10 = ws->u.imet4.last_pres_x10;
		}
		return 1;
	}
	return 0;
}

int sonde_decode_imet4_pkt(const uint8_t *pkt, int len, int16_t rssi_dbm, sonde_data_t *out)
{
	return imet4_decode_internal(pkt, len, 0, rssi_dbm, out);
}

int sonde_imet4_decode_ws(sonde_ws_t *ws, int16_t rssi_dbm, sonde_data_t *out)
{
	if (!ws || ws->ready_len > SONDE_MAX_FRM) return 0;
	return imet4_decode_internal(ws->ready_frame, (int)ws->ready_len, ws, rssi_dbm, out);
}

// ---- iMet-54 / iMet-50 (4800 bps GFSK, 5 samples/bit @ 24 kHz) ----
void sonde_imet54_push(sonde_ws_t *ws)
{
	uint32_t idx = ws->wr - 1u;
	ws->dc += (sonde_sat(ws, idx) - ws->dc) >> 9;
	if (idx < ws->next_s || ws->wr < 170u) return;

	if (ws->state == 0) {
		ws->next_s = idx + 1u;
		uint32_t hdr = 0;
		int32_t abs_sum = 0;
		for (int b = 0; b < 32; b++) {
			int32_t v = sonde_sat(ws, idx - (uint32_t)((31 - b) * 5)) - ws->dc;
			hdr = (hdr << 1) | (v >= 0 ? 1u : 0u);
			abs_sum += (v < 0 ? -v : v);
		}
		if (abs_sum > 32 * 250 && (hdr == 0xAAAA2424u || hdr == 0x5555DBDBu)) {
			ws->pol = (hdr == 0xAAAA2424u) ? 1 : -1;
			ws->lvl = ws->dc;
			ws->state = 1;
			ws->frame[0] = 0x24u; ws->frame[1] = 0x24u;
			memset(ws->frame + 2, 0, 62);
			ws->bits = 16;
			ws->next_s = idx + 6u;
			sonde_st.syncs++;
		}
	} else {
		uint32_t c = idx - 1u;
		int32_t v = (sonde_sat(ws, c) - ws->lvl) * ws->pol;
		int bit = (v >= 0) ? 1 : 0;
		int byte_i = ws->bits >> 3;
		if (byte_i < 64 && bit) ws->frame[byte_i] |= (uint8_t)(0x80u >> (ws->bits & 7));
		ws->bits++;

		int32_t v_prev = (sonde_sat(ws, c - 5u) - ws->lvl) * ws->pol;
		if ((v >= 0) != (v_prev >= 0)) {
			int32_t v_mid = (((sonde_sat(ws, c - 2u) + sonde_sat(ws, c - 3u)) >> 1) - ws->lvl) * ws->pol;
			int32_t av = v < 0 ? -v : v;
			int32_t am = v_mid < 0 ? -v_mid : v_mid;
			if (am > av / 4) {
				if ((v_mid >= 0) == (v >= 0)) ws->next_s += 4u;
				else ws->next_s += 6u;
			} else {
				ws->next_s += 5u;
			}
		} else {
			ws->next_s += 5u;
		}
		if (ws->bits >= 64 * 8) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, 64);
				ws->ready_len = 64;
				WX_SYNC();
				ws->ready_type = (uint8_t)(SONDE_IMET54 + 1);
			}
			ws->state = 0;
		}
	}
}

int sonde_decode_imet54_frame(const uint8_t f[64], int16_t rssi_dbm, sonde_data_t *out)
{
	if (f[0] != 0x24u || f[1] != 0x24u) return 0;
	if (sonde_u16_be(&f[62]) != sonde_crc16_ccitt(f, 62, 0xFFFFu)) return 0;

	sonde_init_data(out, SONDE_IMET54, "iMet-54", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_le(&f[2]);
	uint32_t ser = (uint32_t)sonde_i32_le(&f[4]);
	out->id[0] = 'I'; out->id[1] = '5'; out->id[2] = '4'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;

	out->lat_e5 = sonde_i32_le(&f[8]) / 100;
	out->lon_e5 = sonde_i32_le(&f[12]) / 100;
	out->alt_m  = sonde_i32_le(&f[16]) / 1000;
	out->climb_cm_s = sonde_i16_le(&f[20]);
	out->speed_cm_s = sonde_u16_le(&f[22]);
	out->temp_c_x10 = sonde_i16_le(&f[24]);
	out->humidity = (f[26] <= 100u) ? f[26] : SONDE_HUM_NA;
	out->pressure_x10 = sonde_u16_le(&f[28]);
	out->sats = f[30];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;
	return 1;
}
