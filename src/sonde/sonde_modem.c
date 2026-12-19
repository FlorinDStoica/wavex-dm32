// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: Meteomodem M10 & M20 400-406 MHz decoders (9600 chips/s Manchester GFSK, 25 kHz IF).
#include "sonde_int.h"
#include "../mini.h"

static uint16_t m10_crc16(const uint8_t *bytes, int len)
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

void sonde_modem_push(sonde_ws_t *ws)
{
	uint32_t idx = ws->wr - 1u;
	ws->dc += (sonde_sat(ws, idx) - ws->dc) >> 9;
	if (idx < ws->next_s || ws->wr < 10u) return;

	if (ws->state == 0) {
		ws->next_s = idx + 1u;
		if (ws->wr < 125u) return;
		uint32_t hdr = 0;
		int32_t score = 0;
		for (int b = 0; b < 24; b++) {
			uint32_t p = idx - (uint32_t)((23 - b) * 5);
			int32_t m = sonde_sat(ws, p - 4u) + sonde_sat(ws, p - 3u) - sonde_sat(ws, p - 1u) - sonde_sat(ws, p);
			hdr = (hdr << 1) | (m >= 0 ? 1u : 0u);
			score += (m < 0 ? -m : m);
		}
		int match_m10 = (sonde_st.type == SONDE_M10 && (hdr == 0x649F20u || hdr == 0x9B60DFu));
		int match_m20 = (sonde_st.type == SONDE_M20 && ((hdr & 0xFFFF00u) == 0x452000u || (hdr & 0xFFFF00u) == 0xBADF00u));
		if (score > 24 * 300 && (match_m10 || match_m20)) {
			if (!ws->cand || score > ws->best) {
				ws->cand = match_m10 ? 1 : 2;
				ws->best = score;
				ws->best_at = idx;
				ws->pol = match_m10 ? ((hdr == 0x649F20u) ? 1 : 0) : (((hdr & 0xFFFF00u) == 0x452000u) ? 1 : 0);
				ws->lvl = (int32_t)(hdr & 0xFFu);
			}
		} else if (ws->cand && (idx - ws->best_at) >= 2u) {
			int kind = ws->cand;
			ws->cand = 0;
			ws->state = kind;
			if (kind == 1) {
				ws->frame[0] = 0x64u; ws->frame[1] = 0x9Fu; ws->frame[2] = 0x20u;
				memset(ws->frame + 3, 0, 98);
			} else {
				ws->frame[0] = 0x45u; ws->frame[1] = 0x20u;
				ws->frame[2] = (uint8_t)(ws->pol ? (ws->lvl & 0xFF) : ((ws->lvl ^ 0xFF) & 0xFF));
				memset(ws->frame + 3, 0, 67);
			}
			ws->bits = 24;
			ws->next_s = ws->best_at + 6u;
			sonde_st.syncs++;
		}
	} else {
		uint32_t c = idx - 1u;
		int32_t mf   = 2 * (sonde_sat(ws, c - 4u) + sonde_sat(ws, c - 3u) - sonde_sat(ws, c - 1u) - sonde_sat(ws, c));
		int32_t mf_e = 2 * (sonde_sat(ws, c - 5u) + sonde_sat(ws, c - 4u) - sonde_sat(ws, c - 2u) - sonde_sat(ws, c - 1u));
		int32_t mf_l = 2 * (sonde_sat(ws, c - 3u) + sonde_sat(ws, c - 2u) - sonde_sat(ws, c)      - sonde_sat(ws, c + 1u));
		int bit_raw = (mf >= 0) ? 1 : 0;
		int bit = ws->pol ? bit_raw : (bit_raw ^ 1);
		int target_bytes = (ws->state == 1) ? 101 : 70;
		int byte_i = ws->bits >> 3;
		if (byte_i < target_bytes && bit) ws->frame[byte_i] |= (uint8_t)(0x80u >> (ws->bits & 7));
		ws->bits++;
		int32_t amf  = mf   < 0 ? -mf   : mf;
		int32_t amfe = mf_e < 0 ? -mf_e : mf_e;
		int32_t amfl = mf_l < 0 ? -mf_l : mf_l;
		if (amfe > amf && amfe >= amfl) ws->next_s = idx + 4u;
		else if (amfl > amf && amfl > amfe) ws->next_s = idx + 6u;
		else ws->next_s = idx + 5u;
		if (ws->bits >= target_bytes * 8) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, (size_t)target_bytes);
				ws->ready_len = (uint16_t)target_bytes;
				WX_SYNC();
				ws->ready_type = (uint8_t)((ws->state == 1 ? SONDE_M10 : SONDE_M20) + 1);
			}
			ws->state = 0;
		}
	}
}

int sonde_decode_m10_frame(const uint8_t f[101], int16_t rssi_dbm, sonde_data_t *out)
{
	if (f[0] != 0x64u) return 0;
	if (sonde_u16_be(&f[99]) != m10_crc16(f + 1, 98)) return 0;

	sonde_init_data(out, SONDE_M10, "M10", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_be(&f[28]);
	out->lat_e5 = (int32_t)((int64_t)sonde_i32_be(f + 14) * 36000000LL / 4294967296LL);
	out->lon_e5 = (int32_t)((int64_t)sonde_i32_be(f + 18) * 36000000LL / 4294967296LL);
	out->alt_m  = sonde_i32_be(f + 22) / 1000;
	int32_t ve = (int32_t)sonde_i16_be(f + 4) * 100 / 200;
	int32_t vn = (int32_t)sonde_i16_be(f + 6) * 100 / 200;
	out->climb_cm_s = (int16_t)((int32_t)sonde_i16_be(f + 8) * 100 / 200);
	{
		uint64_t s2 = (uint64_t)((int64_t)ve * ve + (int64_t)vn * vn);
		uint32_t sp = sonde_isqrt_u32(s2 > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)s2);
		out->speed_cm_s = (uint16_t)(sp > 65535u ? 65535u : sp);
	}
	out->sats = f[30];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;

	uint32_t ser = ((uint32_t)f[95] << 16) | ((uint32_t)f[96] << 8) | f[97];
	out->id[0] = 'M'; out->id[1] = '1'; out->id[2] = '0'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;
	return 1;
}

int sonde_decode_m20_frame(const uint8_t f[70], int16_t rssi_dbm, sonde_data_t *out)
{
	if (f[0] != 0x45u || f[1] != 0x20u) return 0;
	if (sonde_u16_be(&f[68]) != m10_crc16(f + 1, 67)) return 0;

	sonde_init_data(out, SONDE_M20, "M20", rssi_dbm);
	out->crc_ok = 1;
	out->frame_num = sonde_u16_le(&f[2]);
	out->batt_mv = (uint16_t)(f[24] * 20u);
	out->lat_e5 = sonde_i32_le(f + 28) / 10;
	out->lon_e5 = sonde_i32_le(f + 32) / 10;
	out->alt_m  = sonde_i32_le(f + 36) / 1000;
	int32_t ve = sonde_i16_le(f + 40);
	int32_t vn = sonde_i16_le(f + 42);
	out->climb_cm_s = sonde_i16_le(f + 44);
	{
		uint64_t s2 = (uint64_t)((int64_t)ve * ve + (int64_t)vn * vn);
		uint32_t sp = sonde_isqrt_u32(s2 > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)s2);
		out->speed_cm_s = (uint16_t)(sp > 65535u ? 65535u : sp);
	}
	out->sats = f[46];
	out->fix_ok = (out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u;

	uint32_t ser = ((uint32_t)f[65] << 16) | ((uint32_t)f[66] << 8) | f[67];
	out->id[0] = 'M'; out->id[1] = '2'; out->id[2] = '0'; out->id[3] = '-';
	for (int i = 5; i >= 0; i--) { out->id[4 + i] = (char)('0' + (ser % 10u)); ser /= 10u; }
	out->id[10] = 0;
	return 1;
}
