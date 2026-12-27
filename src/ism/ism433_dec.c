// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: narrowband 433.92 MHz ISM433 decoders (<= 25 kHz BW) and baseband encoders for RX simulator/test waveform synthesis.
#include "ism433.h"
#include "ism433_bits.h"
#include "../mini.h"

static void set_raw(ism_result_t *r, const uint8_t *b, uint8_t bits)
{
	uint8_t nb = (uint8_t)((bits + 7u) >> 3);
	if (nb > sizeof(r->raw)) nb = sizeof(r->raw);
	memset(r->raw, 0, sizeof(r->raw));
	if (nb) memcpy(r->raw, b, nb);
	r->raw_bits = bits;
}

static void init_res(ism_result_t *r, const char *model, ism_dec_id_t dec_id, int16_t rssi)
{
	memset(r, 0, sizeof(*r));
	strncpy(r->model, model, sizeof(r->model) - 1);
	r->temp_c_x10 = ISM_TEMP_NA;
	r->humidity = ISM_HUM_NA;
	r->battery_ok = ISM_BATT_NA;
	r->rssi_dbm = rssi;
	r->dec_id = dec_id;
}

static char hex_nib(uint8_t v) { return (char)(v < 10 ? '0' + v : 'A' + v - 10); }

// ---- 1. Nexus (nexus.c): 36-bit OOK_PPM ----
static int dec_nexus_bb(const ism_bitbuf_t *bb, int16_t rssi, ism_result_t *out)
{
	int r = ism_bitbuf_find_repeated_prefix(bb, 2, 36, 38);
	if (r < 0) return 0;
	const uint8_t *b = bb->bb[r];
	uint8_t const_bits = (uint8_t)((b[3] >> 4) & 0x0Fu);
	if (const_bits != 0x0Fu) return 0;
	if (b[0] == 0xFFu && b[1] == 0xFFu && b[2] == 0xFFu && b[3] == 0xFFu && (b[4] & 0xF0u) == 0xF0u) return 0;

	init_res(out, "Nexus-TH", ISM_DEC_NEXUS, rssi);
	out->id = b[0];
	out->battery_ok = (uint8_t)((b[1] >> 7) & 1u);
	out->channel = (uint8_t)(((b[1] >> 4) & 3u) + 1u);
	int16_t tr = (int16_t)(((uint16_t)(b[1] & 0x0Fu) << 12) | ((uint16_t)b[2] << 4)) >> 4;
	out->temp_c_x10 = tr;
	uint8_t hum = (uint8_t)(((b[3] & 0x0Fu) << 4) | (b[4] >> 4));
	out->humidity = (hum <= 100u) ? hum : ISM_HUM_NA;
	out->crc_ok = 1;
	strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
	set_raw(out, b, 36);
	return 1;
}

static int dec_nexus(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	ism_slice_ppm(p, 1000, 2000, 5000, 3000, bb);
	if (dec_nexus_bb(bb, rssi, out)) return 1;
	ism_slice_ppm_period(p, 500, 1000, 2000, 5000, 3000, bb);
	return dec_nexus_bb(bb, rssi, out);
}

static int enc_nexus(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 36 || max_syms < 74) return 0;
	int n = 0;
	for (uint8_t i = 0; i < 36; i++) {
		uint8_t bit = (raw[i >> 3] >> (7 - (i & 7))) & 1u;
		syms[n++] = (ism_sym_t){ 500, 1 };
		syms[n++] = (ism_sym_t){ bit ? 2000 : 1000, 0 };
	}
	syms[n++] = (ism_sym_t){ 500, 1 };
	syms[n++] = (ism_sym_t){ 4000, 0 };
	return n;
}

// ---- 2. Oregon Scientific v2.1 (oregon_scientific.c): OOK_MC_ZEROBIT ----
static uint8_t os_get_nibble(const uint8_t *msg, unsigned nib_idx)
{
	uint8_t b = msg[nib_idx >> 1];
	return (nib_idx & 1u) ? (uint8_t)(b & 0x0Fu) : (uint8_t)(b >> 4);
}

static int dec_oregon_v21(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	ism_slice_mc_zerobit(p, 488, 3000, bb);
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		uint16_t nbits = bb->bits_per_row[r];
		if (nbits < 140) continue;
		const uint8_t *row = bb->bb[r];
		// Find sync nibble 0xA (1010) or inverted 0x5 (0101) after preamble
		int sync_pos = -1, inv = 0;
		for (int i = 8; i + 128 <= (int)nbits; i++) {
			uint8_t nib = 0;
			for (int k = 0; k < 4; k++) {
				int bit_i = i + k;
				nib = (uint8_t)((nib << 1) | ((row[bit_i >> 3] >> (7 - (bit_i & 7))) & 1u));
			}
			if (nib == 0x0Au) { sync_pos = i + 4; inv = 0; break; }
			if (nib == 0x05u) { sync_pos = i + 4; inv = 1; break; }
		}
		if (sync_pos < 0) continue;

		// De-interleave v2.1 doubled inverted bits: {~b, b}, 4 bits per nibble LSB-first
		uint8_t msg[12];
		memset(msg, 0, sizeof(msg));
		int max_nib = ((int)nbits - sync_pos) / 8;
		if (max_nib < 16) continue;
		if (max_nib > 20) max_nib = 20;
		int valid_pairs = 1;
		for (int n = 0; n < max_nib; n++) {
			uint8_t nib = 0;
			for (int k = 0; k < 4; k++) {
				int p0 = sync_pos + (n * 4 + k) * 2;
				int p1 = p0 + 1;
				if (p1 >= (int)nbits || (p1 >> 3) >= ISM_MAX_BYTES) { valid_pairs = 0; break; }
				uint8_t b0 = (uint8_t)(((row[p0 >> 3] >> (7 - (p0 & 7))) & 1u) ^ inv);
				uint8_t b1 = (uint8_t)(((row[p1 >> 3] >> (7 - (p1 & 7))) & 1u) ^ inv);
				if (b0 == b1) { valid_pairs = 0; break; }
				nib |= (uint8_t)(b1 << k);
			}
			if (!valid_pairs) break;
			if ((n & 1) == 0) msg[n >> 1] = (uint8_t)(nib << 4);
			else              msg[n >> 1] |= nib;
		}
		if (!valid_pairs) continue;

		uint16_t sid = (uint16_t)((msg[0] << 8) | msg[1]);
		if (sid != 0x1D20u && sid != 0xEC40u && sid != 0xF824u) continue;
		// Verify 8-bit nibble sum checksum at nibbles 16..17 (byte 8, LSB nibble first)
		uint8_t sum = 0;
		for (int n = 0; n < 16; n++) sum = (uint8_t)(sum + os_get_nibble(msg, (unsigned)n));
		uint8_t chk = (uint8_t)(os_get_nibble(msg, 16) | (os_get_nibble(msg, 17) << 4));
		if (sum != chk) continue;

		init_res(out, sid == 0xEC40u ? "Oregon-THN132N" : "Oregon-THGR122N", ISM_DEC_OREGON_V21, rssi);
		out->channel = os_get_nibble(msg, 4);
		out->id = (uint32_t)((os_get_nibble(msg, 6) << 4) | os_get_nibble(msg, 7));
		out->battery_ok = (os_get_nibble(msg, 8) & 0x04u) ? 0 : 1;
		int16_t t10 = (int16_t)(os_get_nibble(msg, 11) * 100 + os_get_nibble(msg, 10) * 10 + os_get_nibble(msg, 9));
		if (os_get_nibble(msg, 12) & 0x08u) t10 = (int16_t)(-t10);
		out->temp_c_x10 = t10;
		if (sid != 0xEC40u) {
			uint8_t hum = (uint8_t)(os_get_nibble(msg, 14) * 10 + os_get_nibble(msg, 13));
			out->humidity = (hum <= 100u) ? hum : ISM_HUM_NA;
		}
		out->crc_ok = 1;
		strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
		set_raw(out, msg, 72);
		return 1;
	}
	return 0;
}

static int mc_emit_bit(ism_sym_t *syms, int n, int max_syms, uint8_t bit, uint16_t half_us)
{
	uint8_t l0 = bit ? 1 : 0;
	uint8_t l1 = bit ? 0 : 1;
	if (n > 0 && syms[n - 1].level == l0 && syms[n - 1].duration_us + half_us <= 60000u) {
		syms[n - 1].duration_us = (uint16_t)(syms[n - 1].duration_us + half_us);
	} else {
		if (n >= max_syms) return n;
		syms[n++] = (ism_sym_t){ half_us, l0 };
	}
	if (n < max_syms) syms[n++] = (ism_sym_t){ half_us, l1 };
	return n;
}

static int enc_oregon_v21(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 72 || max_syms < 360) return 0;
	uint8_t msg[10];
	memset(msg, 0, sizeof(msg));
	memcpy(msg, raw, 9);
	uint8_t sum = 0;
	for (int n = 0; n < 16; n++) sum = (uint8_t)(sum + os_get_nibble(msg, (unsigned)n));
	msg[8] = (uint8_t)(((sum & 0x0Fu) << 4) | ((sum >> 4) & 0x0Fu));

	int n = 0;
	// 16-bit preamble of 1s
	for (int i = 0; i < 16; i++) n = mc_emit_bit(syms, n, max_syms, 1, 488);
	// 4-bit sync nibble 0xA (MSB first: 1,0,1,0)
	for (int k = 3; k >= 0; k--) n = mc_emit_bit(syms, n, max_syms, (0x0Au >> k) & 1u, 488);
	// 18 nibbles, LSB-first per nibble, each bit doubled as {~b, b}
	for (int nib_i = 0; nib_i < 18; nib_i++) {
		uint8_t nib = os_get_nibble(msg, (unsigned)nib_i);
		for (int k = 0; k < 4; k++) {
			uint8_t b = (nib >> k) & 1u;
			n = mc_emit_bit(syms, n, max_syms, (uint8_t)(b ^ 1u), 488);
			n = mc_emit_bit(syms, n, max_syms, b, 488);
		}
	}
	if (n < max_syms) syms[n++] = (ism_sym_t){ 4000, 0 };
	if (n > 1 && syms[0].level == 0) {
		for (int i = 0; i < n - 1; i++) syms[i] = syms[i + 1];
		n--;
	}
	return n;
}

// ---- 3. Acurite 606TX (acurite.c): 32-bit OOK_PPM ----
static int dec_acurite_606tx_bb(const ism_bitbuf_t *bb, int16_t rssi, ism_result_t *out)
{
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		if (bb->bits_per_row[r] != 32) continue;
		const uint8_t *b = bb->bb[r];
		if ((b[0] | b[1] | b[2] | b[3]) == 0) continue;
		if (ism_lfsr_digest8(b, 3, 0x98, 0xF1) != b[3]) continue;
		init_res(out, "Acurite-606TX", ISM_DEC_ACURITE_606TX, rssi);
		out->id = b[0];
		out->battery_ok = (uint8_t)((b[1] >> 7) & 1u);
		int16_t tr = (int16_t)(((uint16_t)(b[1] & 0x0Fu) << 12) | ((uint16_t)b[2] << 4)) >> 4;
		out->temp_c_x10 = tr;
		out->crc_ok = 1;
		strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
		set_raw(out, b, 32);
		return 1;
	}
	return 0;
}

static int dec_acurite_606tx(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	ism_slice_ppm(p, 2000, 4000, 10000, 6000, bb);
	if (dec_acurite_606tx_bb(bb, rssi, out)) return 1;
	ism_slice_ppm_period(p, 500, 2000, 4000, 10000, 6000, bb);
	return dec_acurite_606tx_bb(bb, rssi, out);
}

static int enc_acurite_606tx(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 24 || max_syms < 66) return 0;
	uint8_t b[4];
	memcpy(b, raw, 3);
	b[3] = ism_lfsr_digest8(b, 3, 0x98, 0xF1);
	int n = 0;
	for (int i = 0; i < 32; i++) {
		uint8_t bit = (b[i >> 3] >> (7 - (i & 7))) & 1u;
		syms[n++] = (ism_sym_t){ 500, 1 };
		syms[n++] = (ism_sym_t){ bit ? 4000 : 2000, 0 };
	}
	syms[n++] = (ism_sym_t){ 500, 1 };
	syms[n++] = (ism_sym_t){ 8500, 0 };
	return n;
}

// ---- 4. Acurite 592TXR / Tower (acurite.c): 56-bit OOK_PWM ----
static uint8_t odd_parity8(uint8_t v)
{
	v ^= (uint8_t)(v >> 4);
	v ^= (uint8_t)(v >> 2);
	v ^= (uint8_t)(v >> 1);
	return (uint8_t)(v & 1u);
}

static int dec_acurite_592txr(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	ism_slice_pwm(p, 200, 400, 600, 3000, 1500, bb);
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		if (bb->bits_per_row[r] != 56) continue;
		const uint8_t *b = bb->bb[r];
		uint8_t sum = (uint8_t)(b[0] + b[1] + b[2] + b[3] + b[4] + b[5]);
		if (sum != b[6]) continue;
		if (!odd_parity8(b[2]) || !odd_parity8(b[3]) || !odd_parity8(b[4]) || !odd_parity8(b[5])) continue;

		init_res(out, "Acurite-592TXR", ISM_DEC_ACURITE_592TXR, rssi);
		out->channel = (uint8_t)((b[0] >> 6) + 1u);
		out->id = (uint32_t)(((b[0] & 0x3Fu) << 8) | b[1]);
		out->battery_ok = (uint8_t)((b[2] >> 6) & 1u);
		uint8_t hum = (uint8_t)(b[3] & 0x7Fu);
		out->humidity = (hum <= 100u) ? hum : ISM_HUM_NA;
		int16_t tr = (int16_t)(((uint16_t)(b[4] & 0x7Fu) << 7) | (b[5] & 0x7Fu));
		out->temp_c_x10 = (int16_t)(tr - 1000);
		out->crc_ok = 1;
		strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
		set_raw(out, b, 56);
		return 1;
	}
	return 0;
}

static int enc_acurite_592txr(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 48 || max_syms < 122) return 0;
	uint8_t b[7];
	memcpy(b, raw, 6);
	for (int i = 2; i <= 5; i++) {
		b[i] &= 0x7Fu;
		if (!odd_parity8(b[i])) b[i] |= 0x80u;
	}
	b[6] = (uint8_t)(b[0] + b[1] + b[2] + b[3] + b[4] + b[5]);

	int n = 0;
	for (int i = 0; i < 4; i++) {
		syms[n++] = (ism_sym_t){ 600, 1 };
		syms[n++] = (ism_sym_t){ 600, 0 };
	}
	for (int i = 0; i < 56; i++) {
		uint8_t bit = (b[i >> 3] >> (7 - (i & 7))) & 1u;
		syms[n++] = (ism_sym_t){ bit ? 400 : 200, 1 };
		syms[n++] = (ism_sym_t){ bit ? 200 : 400, 0 };
	}
	syms[n++] = (ism_sym_t){ 600, 0 };
	return n;
}

// ---- 5. LaCrosse TX141-Bv2 (lacrosse_tx141x.c): 40-bit OOK_PWM ----
static int dec_lacrosse_tx141(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	ism_slice_pwm(p, 208, 417, 833, 3000, 1500, bb);
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		if (bb->bits_per_row[r] != 40) continue;
		const uint8_t *b = bb->bb[r];
		if ((b[0] | b[1] | b[2] | b[3] | b[4]) == 0) continue;
		if (ism_lfsr_digest8(b, 4, 0x31, 0xF4) != b[4]) continue;

		init_res(out, "LaCrosse-TX141", ISM_DEC_LACROSSE_TX141, rssi);
		out->id = b[0];
		out->battery_ok = (uint8_t)!((b[1] >> 7) & 1u);
		out->channel = (uint8_t)(((b[1] >> 4) & 3u) + 1u);
		int16_t tr = (int16_t)(((uint16_t)(b[1] & 0x0Fu) << 8) | b[2]);
		out->temp_c_x10 = (int16_t)(tr - 500);
		out->humidity = (b[3] <= 100u) ? b[3] : ISM_HUM_NA;
		out->crc_ok = 1;
		strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
		set_raw(out, b, 40);
		return 1;
	}
	return 0;
}

static int enc_lacrosse_tx141(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 32 || max_syms < 90) return 0;
	uint8_t b[5];
	memcpy(b, raw, 4);
	b[4] = ism_lfsr_digest8(b, 4, 0x31, 0xF4);

	int n = 0;
	for (int i = 0; i < 4; i++) {
		syms[n++] = (ism_sym_t){ 833, 1 };
		syms[n++] = (ism_sym_t){ 833, 0 };
	}
	for (int i = 0; i < 40; i++) {
		uint8_t bit = (b[i >> 3] >> (7 - (i & 7))) & 1u;
		syms[n++] = (ism_sym_t){ bit ? 417 : 208, 1 };
		syms[n++] = (ism_sym_t){ bit ? 208 : 417, 0 };
	}
	syms[n++] = (ism_sym_t){ 833, 0 };
	return n;
}

// ---- 6. EV1527 / PT2262 Remote (generic_remote.c): 24-bit adaptive 1:3 PWM ----
static int dec_ev1527(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	if (np < 48) return 0;
	// Robust short pulse width T estimation (20th percentile, ignores single noise glitches)
	uint16_t samp[64];
	int ns = 0;
	for (uint16_t i = 0; i < np && ns < 64; i++) {
		uint16_t w = p->pulse[i];
		if (w >= 150u && w <= 700u) {
			int j = ns++;
			while (j > 0 && samp[j - 1] > w) { samp[j] = samp[j - 1]; j--; }
			samp[j] = w;
		}
	}
	if (ns < 16) return 0;
	uint16_t t_short = samp[ns / 5];
	uint16_t t_long = (uint16_t)(t_short * 3u);

	// Verify at least 4 long pulses exist in ~1:3 ratio
	int n_long = 0;
	for (uint16_t i = 0; i < np; i++) {
		uint16_t w = p->pulse[i];
		if (w >= (uint16_t)(t_short * 2u) && w <= (uint16_t)(t_short * 5u)) n_long++;
	}
	if (n_long < 4) return 0;

	ism_slice_pwm(p, t_short, t_long, 0, 15000, (uint16_t)(t_short * 6u), bb);
	int r = ism_bitbuf_find_repeated_row(bb, 2, 24);
	if (r < 0 || (bb->bits_per_row[r] != 24 && bb->bits_per_row[r] != 25)) return 0;

	const uint8_t *b = bb->bb[r];
	if ((b[0] | b[1] | b[2]) == 0 || (b[0] == 0xFFu && b[1] == 0xFFu && b[2] == 0xFFu)) return 0;
	init_res(out, "EV1527-Remote", ISM_DEC_EV1527, rssi);
	out->id = ((uint32_t)b[0] << 12) | ((uint32_t)b[1] << 4) | (uint32_t)(b[2] >> 4);
	uint8_t key = (uint8_t)(b[2] & 0x0Fu);
	strcpy(out->state, "KEY 0x");
	out->state[6] = hex_nib(key);
	out->state[7] = 0;
	out->crc_ok = 0; // EV1527 has no CRC, verified by repeat match
	set_raw(out, b, 24);
	return 1;
}

static int enc_ev1527(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 24 || max_syms < 50) return 0;
	int n = 0;
	for (int i = 0; i < 24; i++) {
		uint8_t bit = (raw[i >> 3] >> (7 - (i & 7))) & 1u;
		syms[n++] = (ism_sym_t){ bit ? 1050 : 350, 1 };
		syms[n++] = (ism_sym_t){ bit ? 350 : 1050, 0 };
	}
	syms[n++] = (ism_sym_t){ 350, 1 };
	syms[n++] = (ism_sym_t){ 10850, 0 };
	return n;
}

// ---- 7. Narrowband 2-FSK Weather (lacrosse_tx35 / wh1080): 4800/9600 bps, 0x2DD4 sync, CRC-8 0x31 ----
static void fsk_push_bit(uint64_t *sr, int *seen, uint8_t bit, int *found, ism_result_t *out, int16_t rssi)
{
	if (*found) return;
	*sr = (*sr << 1) | (bit & 1u);
	if (*seen < 56) { (*seen)++; if (*seen < 56) return; }
	uint16_t sync = (uint16_t)((*sr >> 40) & 0xFFFFu);
	int inv = 0;
	if (sync == 0x2DD4u) inv = 0;
	else if (sync == 0xD22Bu) inv = 1;
	else return;

	uint8_t msg[5];
	uint64_t payload = *sr & 0xFFFFFFFFFFULL;
	for (int i = 0; i < 5; i++) {
		msg[i] = (uint8_t)(((payload >> ((4 - i) * 8)) & 0xFFu) ^ (inv ? 0xFFu : 0x00u));
	}
	if ((msg[0] | msg[1] | msg[2] | msg[3] | msg[4]) == 0) return;
	if (ism_crc8(msg, 4, 0x31, 0x00) != msg[4]) return;

	init_res(out, "FSK-NB-TH", ISM_DEC_FSK_NB, rssi);
	out->id = msg[0];
	out->channel = (uint8_t)(((msg[1] >> 4) & 3u) + 1u);
	out->battery_ok = (uint8_t)((msg[1] >> 7) & 1u);
	int16_t tr = (int16_t)(((uint16_t)(msg[1] & 0x0Fu) << 12) | ((uint16_t)msg[2] << 4)) >> 4;
	out->temp_c_x10 = tr;
	out->humidity = (msg[3] <= 100u) ? msg[3] : ISM_HUM_NA;
	out->crc_ok = 1;
	strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
	set_raw(out, msg, 40);
	*found = 1;
}

static int dec_fsk_nb(const ism_pulse_data_t *p, uint16_t baud_bps, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	(void)bb;
	if (!baud_bps) baud_bps = 4800;
	uint16_t bit_us = (uint16_t)(1000000u / baud_bps);
	if (!bit_us) return 0;

	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	uint64_t sr = 0;
	int seen = 0, found = 0;
	for (uint16_t i = 0; i < np && !found; i++) {
		uint32_t m_bits = ((uint32_t)p->pulse[i] + bit_us / 2u) / bit_us;
		if (m_bits == 0) m_bits = 1;
		if (m_bits > 64) m_bits = 64;
		for (uint32_t k = 0; k < m_bits && !found; k++) fsk_push_bit(&sr, &seen, 1u, &found, out, rssi);

		uint16_t g = p->gap[i];
		if (g > 10000u) {
			sr = 0;
			seen = 0;
		} else {
			uint32_t s_bits = ((uint32_t)g + bit_us / 2u) / bit_us;
			if (s_bits == 0) s_bits = 1;
			if (s_bits > 64) s_bits = 64;
			for (uint32_t k = 0; k < s_bits && !found; k++) fsk_push_bit(&sr, &seen, 0u, &found, out, rssi);
		}
	}
	return found;
}

static int enc_fsk_nb(const uint8_t *raw, uint8_t bits, uint16_t baud_bps, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 32 || max_syms < 100) return 0;
	if (!baud_bps) baud_bps = 4800;
	uint16_t bit_us = (uint16_t)(1000000u / baud_bps);

	uint8_t pkt[11];
	pkt[0] = 0xAAu; pkt[1] = 0xAAu; pkt[2] = 0xAAu; pkt[3] = 0xAAu;
	pkt[4] = 0x2Du; pkt[5] = 0xD4u;
	memcpy(&pkt[6], raw, 4);
	pkt[10] = ism_crc8(&pkt[6], 4, 0x31, 0x00);

	int n = 0;
	uint8_t cur_lvl = 2;
	uint16_t run = 0;
	for (int i = 0; i < 88; i++) {
		uint8_t bit = (pkt[i >> 3] >> (7 - (i & 7))) & 1u;
		if (bit == cur_lvl && run < 32) {
			run++;
		} else {
			if (cur_lvl != 2) {
				if (n >= max_syms) return n;
				uint32_t d = (uint32_t)run * bit_us;
				if (d > 65000u) d = 65000u;
				syms[n++] = (ism_sym_t){ (uint16_t)d, cur_lvl };
			}
			cur_lvl = bit;
			run = 1;
		}
	}
	if (run && n < max_syms) {
		uint32_t d = (uint32_t)run * bit_us;
		if (d > 65000u) d = 65000u;
		syms[n++] = (ism_sym_t){ (uint16_t)d, cur_lvl };
	}
	return n;
}

// ---- 8. Prologue / Alecto / Rubicson (prologue.c): 36-bit OOK_PPM ----
static int dec_prologue_bb(const ism_bitbuf_t *bb, int16_t rssi, ism_result_t *out)
{
	int r = ism_bitbuf_find_repeated_prefix(bb, 2, 36, 38);
	if (r < 0) return 0;
	const uint8_t *b = bb->bb[r];
	uint8_t type = (uint8_t)((b[0] >> 4) & 0x0Fu);
	if (type != 0x09u && type != 0x05u) return 0;

	init_res(out, "Prologue-TH", ISM_DEC_PROLOGUE, rssi);
	out->id = (uint32_t)(((b[0] & 0x0Fu) << 4) | (b[1] >> 4));
	out->battery_ok = (uint8_t)((b[1] >> 3) & 1u);
	out->channel = (uint8_t)((b[1] & 0x03u) + 1u);
	int16_t tr = (int16_t)(((uint16_t)b[2] << 8) | (b[3] & 0xF0u)) >> 4;
	out->temp_c_x10 = tr;
	uint8_t hum = (uint8_t)(((b[3] & 0x0Fu) << 4) | (b[4] >> 4));
	out->humidity = (hum <= 100u) ? hum : ISM_HUM_NA;
	out->crc_ok = 1;
	strcpy(out->state, out->battery_ok ? "OK" : "BAT LOW");
	set_raw(out, b, 36);
	return 1;
}

static int dec_prologue(const ism_pulse_data_t *p, int16_t rssi, ism_bitbuf_t *bb, ism_result_t *out)
{
	ism_slice_ppm(p, 2000, 4000, 10000, 6000, bb);
	if (dec_prologue_bb(bb, rssi, out)) return 1;
	ism_slice_ppm_period(p, 500, 2000, 4000, 10000, 6000, bb);
	return dec_prologue_bb(bb, rssi, out);
}

static int enc_prologue(const uint8_t *raw, uint8_t bits, ism_sym_t *syms, int max_syms)
{
	if (!raw || bits < 36 || max_syms < 74) return 0;
	int n = 0;
	for (uint8_t i = 0; i < 36; i++) {
		uint8_t bit = (raw[i >> 3] >> (7 - (i & 7))) & 1u;
		syms[n++] = (ism_sym_t){ 500, 1 };
		syms[n++] = (ism_sym_t){ bit ? 4000 : 2000, 0 };
	}
	syms[n++] = (ism_sym_t){ 500, 1 };
	syms[n++] = (ism_sym_t){ 9000, 0 };
	return n;
}

// ---- 9. Generic RAW-OOK / ASK Unknown-Pulse Fallback Analyzer ----
static char *raw_put_c_lim(char *p, char *end, char c)
{
	if (p < end) *p++ = c;
	*p = 0;
	return p;
}

static char *raw_put_u_lim(char *p, char *end, uint32_t v)
{
	char d[10];
	int k = 0;
	do { d[k++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && k < 10);
	while (k && p < end) *p++ = d[--k];
	*p = 0;
	return p;
}

int ism433_decode_raw_pulses_bb(const void *pulse_data, int16_t rssi_dbm, void *bitbuf, ism_result_t *out)
{
	const ism_pulse_data_t *p = (const ism_pulse_data_t *)pulse_data;
	ism_bitbuf_t *bb = (ism_bitbuf_t *)bitbuf;
	if (!p || !bb || !out) return 0;
	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	if (np < 16) return 0;

	uint16_t samp[64];
	int ns = 0;
	for (uint16_t i = 0; i < np && ns < 64; i++) {
		uint16_t w = p->pulse[i];
		if (w >= 50u && w <= 10000u) {
			int j = ns++;
			while (j > 0 && samp[j - 1] > w) { samp[j] = samp[j - 1]; j--; }
			samp[j] = w;
		}
	}
	if (ns < 8) return 0;
	uint16_t t_s = samp[ns / 4];
	if (t_s < 100u) return 0;
	int good_gaps = 0;
	for (uint16_t i = 0; i < np; i++) {
		if (p->gap[i] >= 100u && p->gap[i] <= 10000u) good_gaps++;
	}
	if (good_gaps < 8) return 0;
	uint16_t t_l = samp[(ns * 3) / 4];
	if (t_l <= t_s) t_l = (uint16_t)(t_s * 2u);

	ism_slice_pwm(p, t_s, t_l, 0, 10000, 6000, bb);
	int best_r = -1;
	uint16_t best_bits = 0;
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		if (bb->bits_per_row[r] > best_bits) {
			best_bits = bb->bits_per_row[r];
			best_r = (int)r;
		}
	}
	if (best_r < 0 || best_bits < 8) return 0;

	init_res(out, "RAW-OOK", ISM_DEC_RAW, rssi_dbm);
	out->id = p->num_pulses;
	out->crc_ok = 0;

	char *q = out->state;
	char *end = out->state + sizeof(out->state) - 1;
	q = raw_put_c_lim(q, end, 'P');
	q = raw_put_u_lim(q, end, p->num_pulses);
	q = raw_put_c_lim(q, end, ' ');
	q = raw_put_u_lim(q, end, t_s);
	q = raw_put_c_lim(q, end, '/');
	q = raw_put_u_lim(q, end, t_l);
	raw_put_c_lim(q, end, 'u');

	uint8_t nbits = (best_bits > 96u) ? 96u : (uint8_t)best_bits;
	set_raw(out, bb->bb[best_r], nbits);
	return 1;
}

int ism433_decode_raw_pulses(const void *pulse_data, int16_t rssi_dbm, ism_result_t *out)
{
	ism_bitbuf_t bb;
	return ism433_decode_raw_pulses_bb(pulse_data, rssi_dbm, &bb, out);
}

static int decode_ook_pass(const ism_pulse_data_t *p, ism_dec_id_t filter, uint8_t dec_mask, int16_t rssi_dbm, ism_bitbuf_t *bb, ism_result_t *out)
{
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_NEXUS) {
		if ((dec_mask & (1u << (ISM_DEC_NEXUS - 1))) && dec_nexus(p, rssi_dbm, bb, out)) return 1;
	}
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_OREGON_V21) {
		if ((dec_mask & (1u << (ISM_DEC_OREGON_V21 - 1))) && dec_oregon_v21(p, rssi_dbm, bb, out)) return 1;
	}
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_ACURITE_606TX) {
		if ((dec_mask & (1u << (ISM_DEC_ACURITE_606TX - 1))) && dec_acurite_606tx(p, rssi_dbm, bb, out)) return 1;
	}
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_ACURITE_592TXR) {
		if ((dec_mask & (1u << (ISM_DEC_ACURITE_592TXR - 1))) && dec_acurite_592txr(p, rssi_dbm, bb, out)) return 1;
	}
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_LACROSSE_TX141) {
		if ((dec_mask & (1u << (ISM_DEC_LACROSSE_TX141 - 1))) && dec_lacrosse_tx141(p, rssi_dbm, bb, out)) return 1;
	}
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_PROLOGUE) {
		if ((dec_mask & (1u << (ISM_DEC_PROLOGUE - 1))) && dec_prologue(p, rssi_dbm, bb, out)) return 1;
	}
	if (filter == ISM_DEC_ALL || filter == ISM_DEC_EV1527) {
		if ((dec_mask & (1u << (ISM_DEC_EV1527 - 1))) && dec_ev1527(p, rssi_dbm, bb, out)) return 1;
	}
	return 0;
}

static void invert_pulse_data(const ism_pulse_data_t *src, ism_pulse_data_t *dst)
{
	uint16_t np = src->num_pulses > ISM_MAX_PULSES ? ISM_MAX_PULSES : src->num_pulses;
	if (np < 2u) { dst->num_pulses = 0; return; }
	uint16_t n = 0;
	for (uint16_t i = 0; i + 1u < np; i++) {
		dst->pulse[n] = src->gap[i];
		dst->gap[n]   = src->pulse[i + 1u];
		n++;
	}
	if (n > 0 && dst->gap[n - 1u] < 10000u) dst->gap[n - 1u] = 15000u;
	dst->num_pulses = n;
}

// ---- Public Dispatch ----
int ism433_decode_pulses_bb_inv(const void *pulse_data, ism_dec_id_t filter, uint8_t dec_mask, uint16_t baud_bps, int16_t rssi_dbm, void *bitbuf, void *inv_buf, ism_result_t *out)
{
	const ism_pulse_data_t *p = (const ism_pulse_data_t *)pulse_data;
	ism_bitbuf_t *bb = (ism_bitbuf_t *)bitbuf;
	if (!p || !bb || !out || p->num_pulses < 8) return 0;

	if (filter == ISM_DEC_FSK_NB) {
		return (dec_mask & (1u << (ISM_DEC_FSK_NB - 1))) ? dec_fsk_nb(p, baud_bps, rssi_dbm, bb, out) : 0;
	}

	if (decode_ook_pass(p, filter, dec_mask, rssi_dbm, bb, out)) return 1;
	if (inv_buf && p->num_pulses >= 12u) {
		ism_pulse_data_t *inv = (ism_pulse_data_t *)inv_buf;
		invert_pulse_data(p, inv);
		if (inv->num_pulses >= 8u && decode_ook_pass(inv, filter, dec_mask, rssi_dbm, bb, out)) return 1;
	}
	return 0;
}

int ism433_decode_pulses_bb(const void *pulse_data, ism_dec_id_t filter, uint8_t dec_mask, uint16_t baud_bps, int16_t rssi_dbm, void *bitbuf, ism_result_t *out)
{
	return ism433_decode_pulses_bb_inv(pulse_data, filter, dec_mask, baud_bps, rssi_dbm, bitbuf, 0, out);
}

int ism433_decode_pulses(const void *pulse_data, ism_dec_id_t filter, uint8_t dec_mask, uint16_t baud_bps, int16_t rssi_dbm, ism_result_t *out)
{
	ism_bitbuf_t bb;
	return ism433_decode_pulses_bb(pulse_data, filter, dec_mask, baud_bps, rssi_dbm, &bb, out);
}

int ism433_encode_frame(ism_dec_id_t dec_id, const uint8_t *raw, uint8_t raw_bits, uint16_t baud_bps, ism_sym_t *syms, int max_syms)
{
	switch (dec_id) {
	case ISM_DEC_ALL:
	case ISM_DEC_NEXUS:          return enc_nexus(raw, raw_bits, syms, max_syms);
	case ISM_DEC_OREGON_V21:     return enc_oregon_v21(raw, raw_bits, syms, max_syms);
	case ISM_DEC_ACURITE_606TX:  return enc_acurite_606tx(raw, raw_bits, syms, max_syms);
	case ISM_DEC_ACURITE_592TXR: return enc_acurite_592txr(raw, raw_bits, syms, max_syms);
	case ISM_DEC_LACROSSE_TX141: return enc_lacrosse_tx141(raw, raw_bits, syms, max_syms);
	case ISM_DEC_EV1527:         return enc_ev1527(raw, raw_bits, syms, max_syms);
	case ISM_DEC_FSK_NB:         return enc_fsk_nb(raw, raw_bits, baud_bps, syms, max_syms);
	case ISM_DEC_PROLOGUE:       return enc_prologue(raw, raw_bits, syms, max_syms);
	default: return 0;
	}
}
