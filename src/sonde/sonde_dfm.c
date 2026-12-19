// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: Graw DFM17 / DFM09 / DFM06 / PS-15 400-406 MHz decoder (2500 bps Manchester GFSK, Hamming(8,4)).
#include "sonde_int.h"
#include "../mini.h"

// 2500 bps @ 24 kHz = 9.6 samples/bit (Q16 phase step = 629146)
#define DFM_STEP_Q16 629146u

// Hamming(8,4) decode: returns 4-bit nibble (0..15), or -1 on uncorrectable 2-bit error
static int dfm_hamming_dec(uint8_t cw, int *errs)
{
	// Standard DFM Hamming(8,4) systematic codeword: data[3:0] in upper nibble, parity[3:0] in lower
	static const uint8_t h_rows[4] = { 0xE8u, 0xD4u, 0xB2u, 0x71u };
	uint8_t syn = 0;
	for (int r = 0; r < 4; r++) {
		uint8_t v = (uint8_t)(cw & h_rows[r]);
		uint8_t p = 0;
		for (int b = 0; b < 8; b++) p ^= (uint8_t)((v >> b) & 1u);
		if (p) syn |= (uint8_t)(1u << r);
	}
	if (syn == 0) return (cw >> 4) & 0x0Fu;

	// Single-bit syndrome lookup (8 bit positions)
	for (int b = 0; b < 8; b++) {
		uint8_t s = 0;
		for (int r = 0; r < 4; r++) {
			if ((h_rows[r] >> b) & 1u) s |= (uint8_t)(1u << r);
		}
		if (s == syn) {
			cw ^= (uint8_t)(1u << b);
			if (errs) (*errs)++;
			return (cw >> 4) & 0x0Fu;
		}
	}
	return -1; // uncorrectable double-bit error
}

void sonde_dfm_push(sonde_ws_t *ws)
{
	uint32_t idx = ws->wr - 1u;
	ws->dc += (sonde_sat(ws, idx) - ws->dc) >> 9;
	if (ws->wr < 12u) return;

	if (ws->state == 0) {
		// Hunt 16-bit DFM sync 0x45CF / 0xBA30 at ~9.6 samples/bit with peak alignment
		if (ws->wr < 165u) return;
		uint16_t hdr = 0;
		int32_t score = 0;
		for (int b = 0; b < 16; b++) {
			uint32_t p = idx - (uint32_t)((15 - b) * 96u / 10u);
			int32_t m = 0;
			for (uint32_t k = 0; k < 4u; k++) m += sonde_sat(ws, p - 8u + k) - sonde_sat(ws, p - 3u + k);
			hdr = (uint16_t)((hdr << 1) | (m >= 0 ? 1u : 0u));
			score += (m < 0 ? -m : m);
		}
		if (score > 16 * 320 && (hdr == 0x45CFu || hdr == 0xBA30u)) {
			if (!ws->cand || score > ws->best) {
				ws->cand = 1;
				ws->best = score;
				ws->best_at = idx;
				ws->pol = (hdr == 0x45CFu) ? 1 : 0;
			}
		} else if (ws->cand && (idx - ws->best_at) >= 6u) {
			ws->cand = 0;
			ws->state = 1;
			ws->bits = 0;
			memset(ws->frame, 0, 33);
			uint32_t adv = DFM_STEP_Q16;
			ws->next_s = ws->best_at + 1u + (adv >> 16);
			ws->phase_acc = adv & 0xFFFFu;
			sonde_st.syncs++;
		}
	} else {
		if (idx < ws->next_s) return;
		uint32_t c = idx - 1u;
		int32_t m = 0, m_e = 0, m_l = 0;
		for (uint32_t k = 0; k < 4u; k++) {
			m   += sonde_sat(ws, c - 8u + k) - sonde_sat(ws, c - 3u + k);
			m_e += sonde_sat(ws, c - 9u + k) - sonde_sat(ws, c - 4u + k);
			m_l += sonde_sat(ws, c - 7u + k) - sonde_sat(ws, c - 2u + k);
		}
		int bit = (m >= 0) ? 1 : 0;
		if (!ws->pol) bit ^= 1;
		int byte_i = ws->bits >> 3;
		if (byte_i < 33 && bit) ws->frame[byte_i] |= (uint8_t)(0x80u >> (ws->bits & 7));
		int prev_bit = (ws->bits > 0) ? ((ws->frame[(ws->bits - 1) >> 3] >> (7 - ((ws->bits - 1) & 7))) & 1) : -1;
		ws->bits++;
		uint32_t step = DFM_STEP_Q16;
		if (prev_bit == bit) {
			// On repeated bits (1->1 or 0->0), Manchester is strictly symmetric around bit center
			int32_t am  = m   < 0 ? -m   : m;
			int32_t ame = m_e < 0 ? -m_e : m_e;
			int32_t aml = m_l < 0 ? -m_l : m_l;
			if (ame > am && ame >= aml) step -= (DFM_STEP_Q16 / 32u);
			else if (aml > am && aml > ame) step += (DFM_STEP_Q16 / 32u);
		}
		uint32_t acc = ws->phase_acc + step;
		ws->next_s = idx + (acc >> 16);
		ws->phase_acc = acc & 0xFFFFu;
		if (ws->bits >= 264) {
			if (!ws->ready_type) {
				memcpy(ws->ready_frame, ws->frame, 33);
				ws->ready_len = 33;
				WX_SYNC();
				ws->ready_type = (uint8_t)(SONDE_DFM + 1);
			}
			ws->state = 0;
		}
	}
}

static int dfm_deinterleave_block(const uint8_t *raw, int n_cw, uint8_t *nib_out)
{
	int errs = 0;
	for (int c = 0; c < n_cw; c++) {
		uint8_t cw = 0;
		for (int b = 0; b < 8; b++) {
			int bit_idx = b * n_cw + c;
			uint8_t bit = (raw[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1u;
			cw = (uint8_t)((cw << 1) | bit);
		}
		int n = dfm_hamming_dec(cw, &errs);
		if (n < 0) return -1;
		nib_out[c] = (uint8_t)n;
	}
	return errs;
}

static void dfm_parse_dat(const uint8_t nib[13], sonde_ws_t *ws, sonde_data_t *out)
{
	uint32_t val = 0;
	for (int i = 0; i < 8; i++) val = (val << 4) | (nib[i] & 0x0Fu);
	uint16_t aux = (uint16_t)(((uint16_t)nib[8] << 12) | ((uint16_t)nib[9] << 8) |
	                          ((uint16_t)nib[10] << 4) | nib[11]);
	uint8_t tag = nib[12] & 0x0Fu;

	if (tag == 0x2u) {
		int32_t lat = (int32_t)val / 100;
		if (ws) { ws->u.dfm.lat_e5 = lat; ws->u.dfm.speed_cm_s = aux; ws->u.dfm.have_pos |= 1u; }
		out->lat_e5 = lat;
		out->speed_cm_s = aux;
	} else if (tag == 0x3u) {
		int32_t lon = (int32_t)val / 100;
		if (ws) { ws->u.dfm.lon_e5 = lon; ws->u.dfm.have_pos |= 2u; }
		out->lon_e5 = lon;
	} else if (tag == 0x4u) {
		int32_t alt = (int32_t)val / 100;
		int16_t cl = (int16_t)aux;
		if (ws) { ws->u.dfm.alt_m = alt; ws->u.dfm.climb_cm_s = cl; ws->u.dfm.have_pos |= 4u; }
		out->alt_m = alt;
		out->climb_cm_s = cl;
	}
}

static void dfm_format_id(uint32_t ser, uint8_t sub, char *id_out, char *sub_out)
{
	if (sub == 0x0Du || sub == 0x0Eu) strcpy(sub_out, "DFM17");
	else if (sub == 0x0Au || sub == 0x0Bu || sub == 0x0Cu) strcpy(sub_out, "DFM09");
	else if (sub == 0x06u) strcpy(sub_out, "DFM06");
	else strcpy(sub_out, "DFM");

	id_out[0] = 'D'; id_out[1] = 'F'; id_out[2] = 'M'; id_out[3] = '-';
	for (int i = 7; i >= 0; i--) {
		id_out[4 + i] = (char)('0' + (ser % 10u));
		ser /= 10u;
	}
	id_out[12] = 0;
}

static int dfm_decode_internal(const uint8_t frame[33], sonde_ws_t *ws, int16_t rssi_dbm, sonde_data_t *out)
{
	uint8_t or_all = 0, and_all = 0xFFu;
	for (int i = 0; i < 33; i++) { or_all |= frame[i]; and_all &= frame[i]; }
	if (or_all == 0 || and_all == 0xFFu) return 0;

	uint8_t conf[7], dat1[13], dat2[13];
	if (dfm_deinterleave_block(&frame[0], 7, conf) < 0) return 0;
	if (dfm_deinterleave_block(&frame[7], 13, dat1) < 0) return 0;
	if (dfm_deinterleave_block(&frame[20], 13, dat2) < 0) return 0;

	sonde_init_data(out, SONDE_DFM, "DFM", rssi_dbm);

	uint8_t ch = conf[0] & 0x0Fu;
	if (ch == 0u) {
		uint32_t ser = 0;
		for (int i = 1; i <= 5; i++) ser = (ser << 4) | (conf[i] & 0x0Fu);
		uint8_t sub = conf[6] & 0x0Fu;
		if (ws) { ws->u.dfm.serial = ser; ws->u.dfm.subtype_code = sub; }
		dfm_format_id(ser, sub, out->id, out->subtype);
	} else if (ws && ws->u.dfm.serial) {
		dfm_format_id(ws->u.dfm.serial, ws->u.dfm.subtype_code, out->id, out->subtype);
	} else {
		strcpy(out->id, "DFM-WAIT");
	}

	if (ws) {
		ws->u.dfm.frame_num++;
		out->frame_num = ws->u.dfm.frame_num;
		out->lat_e5 = ws->u.dfm.lat_e5;
		out->lon_e5 = ws->u.dfm.lon_e5;
		out->alt_m = ws->u.dfm.alt_m;
		out->climb_cm_s = ws->u.dfm.climb_cm_s;
		out->speed_cm_s = ws->u.dfm.speed_cm_s;
	}

	dfm_parse_dat(dat1, ws, out);
	dfm_parse_dat(dat2, ws, out);

	out->fix_ok = ws ? ((ws->u.dfm.have_pos & 3u) == 3u ? 1u : 0u) : ((out->lat_e5 != 0 || out->lon_e5 != 0) ? 1u : 0u);
	out->crc_ok = 1;
	return 1;
}

int sonde_dfm_decode_ws(sonde_ws_t *ws, int16_t rssi_dbm, sonde_data_t *out)
{
	return dfm_decode_internal(ws->ready_frame, ws, rssi_dbm, out);
}

int sonde_decode_dfm_frame(const uint8_t frame[33], int16_t rssi_dbm, sonde_data_t *out)
{
	return dfm_decode_internal(frame, 0, rssi_dbm, out);
}
