// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: Vaisala RS41 (SG/SGP/SGM/NG/RD41) and RS92 (SGP/RD94) 400-406 MHz decoders.
#include "sonde_int.h"
#include "../fmath.h"
#include "../mini.h"

static const uint8_t rs41_mask[64] = {
	0x96,0x83,0x3E,0x51,0xB1,0x49,0x08,0x98, 0x32,0x05,0x59,0x0E,0xF9,0x44,0xC6,0x26,
	0x21,0x60,0xC2,0xEA,0x79,0x5D,0x6D,0xA1, 0x54,0x69,0x47,0x0C,0xDC,0xE8,0x5C,0xF1,
	0xF7,0x76,0x82,0x7F,0x07,0x99,0xA2,0x2C, 0x93,0x7C,0x30,0x63,0xF5,0x10,0x2E,0x61,
	0xD0,0xBC,0xB4,0xB6,0x06,0xAA,0xF4,0x23, 0x78,0x6E,0x3B,0xAE,0xBF,0x7B,0x4C,0xC1,
};

static const uint8_t rs41_sync[8] = { 0x10, 0xB6, 0xCA, 0x11, 0x22, 0x96, 0x12, 0xF8 };
static const uint8_t rs92_sync[6] = { 0x2A, 0x2A, 0x2A, 0x2A, 0x2A, 0x10 };

// ---- Vaisala RS41 (4800 bps GFSK, 5 samples/bit @ 24 kHz) ----
void sonde_rs41_push(sonde_ws_t *ws)
{
	uint32_t idx = ws->wr - 1u;
	int32_t s = sonde_sat(ws, idx);
	ws->dc += (s - ws->dc) >> 9;

	if (ws->state == 0) {
		if (ws->wr < 330u) return;
		int32_t corr = 0, abs_sum = 0;
		uint32_t base = idx - 315u;
		for (int b = 0; b < 64; b++) {
			int32_t v = sonde_sat(ws, base + (uint32_t)(b * 5)) - ws->dc;
			int bit = (rs41_sync[b >> 3] >> (b & 7)) & 1;
			corr += bit ? v : -v;
			abs_sum += (v < 0 ? -v : v);
		}
		int32_t mag = corr < 0 ? -corr : corr;
		if (abs_sum > 32000 && mag * 10 > abs_sum * 7) {
			if (!ws->cand || mag > ws->best) {
				ws->cand = 1;
				ws->best = mag;
				ws->best_at = idx;
				ws->pol = (corr >= 0) ? 1 : -1;
				ws->lvl = ws->dc;
			}
		} else if (ws->cand && (idx - ws->best_at) >= 3u) {
			ws->cand = 0;
			ws->state = 1;
			ws->bits = 64;
			memcpy(ws->frame, rs41_sync, 8);
			memset(ws->frame + 8, 0, 312);
			ws->next_s = ws->best_at + 6u;
			sonde_st.syncs++;
		}
	} else if (idx == ws->next_s) {
		uint32_t c = idx - 1u;
		int32_t v = (sonde_sat(ws, c) - ws->lvl) * ws->pol;
		int bit = (v >= 0) ? 1 : 0;
		int byte_i = ws->bits >> 3;
		if (byte_i < 320 && bit) ws->frame[byte_i] |= (uint8_t)(1u << (ws->bits & 7));
		ws->bits++;

		int32_t v_prev = (sonde_sat(ws, c - 5u) - ws->lvl) * ws->pol;
		if ((v >= 0) != (v_prev >= 0)) {
			// Gardner zero-crossing TED at exact bit midpoint (c - 2.5)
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

		if (ws->bits >= 320 * 8) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, 320);
				ws->ready_len = 320;
				WX_SYNC();
				ws->ready_type = (uint8_t)(SONDE_RS41 + 1);
			}
			ws->state = 0;
		}
	}
}

static void rs41_classify_subtype(const uint8_t *pl, uint8_t slen, char *sub_out)
{
	strcpy(sub_out, "RS41-SG");
	if (slen < 22) return;
	for (int i = 12; i + 4 <= (int)slen; i++) {
		if (pl[i] == 'R' && pl[i + 1] == 'S' && pl[i + 2] == '4' && pl[i + 3] == '1') {
			int k = 0;
			while (i + k < (int)slen && k < 10 && pl[i + k] >= 33 && pl[i + k] < 127) {
				sub_out[k] = (char)pl[i + k];
				k++;
			}
			sub_out[k] = 0;
			return;
		}
		if (pl[i] == 'R' && pl[i + 1] == 'D' && pl[i + 2] == '4' && pl[i + 3] == '1') {
			strcpy(sub_out, "RD41");
			return;
		}
	}
}

int sonde_decode_rs41_frame(const uint8_t raw_frame[320], int16_t rssi_dbm, sonde_data_t *out)
{
	uint8_t buf[320];
	for (int i = 0; i < 320; i++) buf[i] = (uint8_t)(raw_frame[i] ^ rs41_mask[i & 63]);

	sonde_init_data(out, SONDE_RS41, "RS41-SG", rssi_dbm);

	int pos = 0x38;
	int got_status = 0, got_gps = 0;
	while (pos + 4 < 320) {
		uint8_t stype = buf[pos];
		uint8_t slen = buf[pos + 1];
		if (stype == 0x00 || stype == 0xFF || pos + 2 + slen + 2 > 320) break;
		const uint8_t *pl = &buf[pos + 2];
		uint16_t crc_pkt = sonde_u16_le(&buf[pos + 2 + slen]);
		if (crc_pkt == sonde_crc16_ccitt(pl, slen, 0xFFFFu)) {
			if (stype == 0x79 && slen >= 12) {
				out->frame_num = sonde_u16_le(pl);
				for (int k = 0; k < 8; k++) {
					char c = (char)pl[2 + k];
					out->id[k] = (c >= 32 && c < 127) ? c : ' ';
				}
				out->id[8] = 0;
				out->batt_mv = (uint16_t)(pl[10] * 100u);
				rs41_classify_subtype(pl, slen, out->subtype);
				got_status = 1;
			} else if (stype == 0x7B && slen >= 19) {
				double x = (double)sonde_i32_le(pl + 0) * 0.01;
				double y = (double)sonde_i32_le(pl + 4) * 0.01;
				double z = (double)sonde_i32_le(pl + 8) * 0.01;
				sonde_ecef_to_wgs84(x, y, z, &out->lat_e5, &out->lon_e5, &out->alt_m);
				double vx = (double)sonde_i16_le(pl + 12);
				double vy = (double)sonde_i16_le(pl + 14);
				double vz = (double)sonde_i16_le(pl + 16);
				double lat_r = (double)out->lat_e5 * 1e-5 * (M_PI_D / 180.0);
				double lon_r = (double)out->lon_e5 * 1e-5 * (M_PI_D / 180.0);
				double sl = m_sin(lat_r), cl = m_cos(lat_r);
				double so = m_sin(lon_r), co = m_cos(lon_r);
				double ve = -so * vx + co * vy;
				double vn = -sl * co * vx - sl * so * vy + cl * vz;
				double vu =  cl * co * vx + cl * so * vy + sl * vz;
				if (vu > 32767.0) vu = 32767.0;
				else if (vu < -32768.0) vu = -32768.0;
				out->climb_cm_s = (int16_t)vu;
				double spd = m_sqrt(ve * ve + vn * vn);
				if (spd > 65535.0) spd = 65535.0;
				else if (spd < 0.0) spd = 0.0;
				out->speed_cm_s = (uint16_t)spd;
				out->sats = pl[18];
				out->fix_ok = 1;
				got_gps = 1;
			} else if (stype == 0x7C && slen >= 2 && !out->sats) {
				out->sats = pl[0];
			}
		}
		pos += 2 + slen + 2;
	}

	if (!got_status && !got_gps) return 0;
	out->crc_ok = 1;
	return 1;
}

// ---- Vaisala RS92-SGP / RD94 (2400 bps Manchester GFSK, 10 samples/data bit @ 24 kHz) ----
void sonde_rs92_push(sonde_ws_t *ws)
{
	uint32_t idx = ws->wr - 1u;
	ws->dc += (sonde_sat(ws, idx) - ws->dc) >> 9;
	if (idx < ws->next_s || ws->wr < 12u) return;

	if (ws->state == 0) {
		ws->next_s = idx + 1u;
		if (ws->wr < 490u) return;
		uint64_t hdr = 0;
		int32_t abs_sum = 0;
		for (int b = 0; b < 48; b++) {
			uint32_t p = idx - (uint32_t)((47 - b) * 10);
			int32_t m = 0;
			for (uint32_t k = 0; k < 5u; k++) m += sonde_sat(ws, p - 9u + k) - sonde_sat(ws, p - 4u + k);
			hdr = (hdr << 1) | (m >= 0 ? 1ULL : 0ULL);
			abs_sum += (m < 0 ? -m : m);
		}
		if (abs_sum > 48 * 400 && ((hdr & 0xFFFFFFFFFFFFULL) == 0x2A2A2A2A2A10ULL || (hdr & 0xFFFFFFFFFFFFULL) == 0xD5D5D5D5D5EFULL)) {
			ws->pol = ((hdr & 0xFFFFFFFFFFFFULL) == 0x2A2A2A2A2A10ULL) ? 1 : 0;
			ws->state = 1;
			memcpy(ws->frame, rs92_sync, 6);
			memset(ws->frame + 6, 0, 234);
			ws->bits = 48;
			ws->next_s = idx + 11u;
			sonde_st.syncs++;
		}
	} else {
		uint32_t c = idx - 1u;
		int32_t mf = 0, mf_e = 0, mf_l = 0;
		for (uint32_t k = 0; k < 5u; k++) {
			mf   += sonde_sat(ws, c - 9u + k) - sonde_sat(ws, c - 4u + k);
			mf_e += sonde_sat(ws, c - 10u + k) - sonde_sat(ws, c - 5u + k);
			mf_l += sonde_sat(ws, c - 8u + k) - sonde_sat(ws, c - 3u + k);
		}
		int bit_raw = (mf >= 0) ? 1 : 0;
		int bit = ws->pol ? bit_raw : (bit_raw ^ 1);
		int byte_i = ws->bits >> 3;
		if (byte_i < 240 && bit) ws->frame[byte_i] |= (uint8_t)(1u << (ws->bits & 7));
		ws->bits++;
		int32_t amf  = mf   < 0 ? -mf   : mf;
		int32_t amfe = mf_e < 0 ? -mf_e : mf_e;
		int32_t amfl = mf_l < 0 ? -mf_l : mf_l;
		if (amfe > amf && amfe >= amfl) ws->next_s = idx + 9u;
		else if (amfl > amf && amfl > amfe) ws->next_s = idx + 11u;
		else ws->next_s = idx + 10u;
		if (ws->bits >= 240 * 8) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, 240);
				ws->ready_len = 240;
				WX_SYNC();
				ws->ready_type = (uint8_t)(SONDE_RS92 + 1);
			}
			ws->state = 0;
		}
	}
}

int sonde_decode_rs92_frame(const uint8_t frame[240], int16_t rssi_dbm, sonde_data_t *out)
{
	sonde_init_data(out, SONDE_RS92, "RS92-SGP", rssi_dbm);

	int pos = 6;
	int got_status = 0;
	while (pos + 4 < 240) {
		uint8_t stype = frame[pos];
		int slen = (int)frame[pos + 1] * 2;
		if (stype == 0x00 || stype == 0xFF || pos + 2 + slen + 2 > 240) break;
		const uint8_t *pl = &frame[pos + 2];
		uint16_t crc_pkt = sonde_u16_le(&frame[pos + 2 + slen]);
		if (crc_pkt == sonde_crc16_ccitt(pl, (unsigned)slen, 0xFFFFu)) {
			if (stype == 0x65 && slen >= 12) {
				out->frame_num = sonde_u16_le(pl);
				for (int k = 0; k < 8; k++) {
					char c = (char)pl[4 + k];
					out->id[k] = (c >= 32 && c < 127) ? c : ' ';
				}
				out->id[8] = 0;
				got_status = 1;
			}
		}
		pos += 2 + slen + 2;
	}

	if (!got_status) return 0;
	out->crc_ok = 1;
	out->fix_ok = 0; // RS92 raw pseudoranges require external RINEX ephemeris
	return 1;
}
