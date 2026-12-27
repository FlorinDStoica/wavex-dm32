// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: zero-allocation bitbuffer and pulse_slicer ported from ISM433.
#include "ism433_bits.h"
#include "../mini.h"

void ism_bitbuf_clear(ism_bitbuf_t *bb)
{
	bb->num_rows = 0;
	for (int i = 0; i < ISM_MAX_ROWS; i++) bb->bits_per_row[i] = 0;
	memset(bb->bb, 0, sizeof(bb->bb));
}

void ism_bitbuf_add_bit(ism_bitbuf_t *bb, int bit)
{
	if (bb->num_rows == 0) bb->num_rows = 1;
	uint16_t r = (uint16_t)(bb->num_rows - 1);
	if (r >= ISM_MAX_ROWS) return;
	uint16_t b = bb->bits_per_row[r];
	if (b >= ISM_MAX_BYTES * 8) return;
	if (bit) bb->bb[r][b >> 3] |= (uint8_t)(0x80u >> (b & 7));
	else     bb->bb[r][b >> 3] &= (uint8_t)~(0x80u >> (b & 7));
	bb->bits_per_row[r] = (uint16_t)(b + 1);
}

void ism_bitbuf_add_row(ism_bitbuf_t *bb)
{
	if (bb->num_rows == 0) return;
	uint16_t last = (uint16_t)(bb->num_rows - 1);
	if (bb->bits_per_row[last] == 0) return;
	if (bb->num_rows < ISM_MAX_ROWS) {
		bb->num_rows++;
		return;
	}
	// Buffer full: if the final slot only holds a short glitch (< 8 bits), recycle it so real frames still fit
	if (bb->bits_per_row[last] < 8u) {
		bb->bits_per_row[last] = 0;
		memset(bb->bb[last], 0, ISM_MAX_BYTES);
	}
}

void ism_bitbuf_invert(ism_bitbuf_t *bb)
{
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		uint16_t nb = (uint16_t)((bb->bits_per_row[r] + 7u) >> 3);
		for (uint16_t i = 0; i < nb; i++) bb->bb[r][i] ^= 0xFFu;
	}
}

int ism_bitbuf_find_repeated_row(const ism_bitbuf_t *bb, int min_repeats, int min_bits)
{
	for (uint16_t r = 0; r < bb->num_rows; r++) {
		uint16_t bits = bb->bits_per_row[r];
		if ((int)bits < min_bits) continue;
		uint16_t bytes = (uint16_t)(bits >> 3);
		uint8_t rem = (uint8_t)(bits & 7u);
		uint8_t mask = rem ? (uint8_t)(0xFFu << (8u - rem)) : 0u;
		int count = 1;
		for (uint16_t j = (uint16_t)(r + 1); j < bb->num_rows; j++) {
			if (bb->bits_per_row[j] != bits) continue;
			if (bytes && memcmp(bb->bb[r], bb->bb[j], bytes) != 0) continue;
			if (rem && ((bb->bb[r][bytes] ^ bb->bb[j][bytes]) & mask) != 0) continue;
			count++;
		}
		if (count >= min_repeats) return (int)r;
	}
	return -1;
}

int ism_bitbuf_find_repeated_prefix(const ism_bitbuf_t *bb, int min_repeats, uint16_t match_bits, uint16_t max_bits)
{
	if (!bb || !match_bits || match_bits > ISM_MAX_BYTES * 8u) return -1;
	uint16_t bytes = (uint16_t)(match_bits >> 3);
	uint8_t rem = (uint8_t)(match_bits & 7u);
	uint8_t mask = rem ? (uint8_t)(0xFFu << (8u - rem)) : 0u;
	uint16_t nr = bb->num_rows > ISM_MAX_ROWS ? ISM_MAX_ROWS : bb->num_rows;
	for (uint16_t r = 0; r < nr; r++) {
		uint16_t br = bb->bits_per_row[r];
		if (br < match_bits || (max_bits && br > max_bits)) continue;
		int count = 1;
		for (uint16_t j = (uint16_t)(r + 1); j < nr; j++) {
			uint16_t bj = bb->bits_per_row[j];
			if (bj < match_bits || (max_bits && bj > max_bits)) continue;
			if (bytes && memcmp(bb->bb[r], bb->bb[j], bytes) != 0) continue;
			if (rem && ((bb->bb[r][bytes] ^ bb->bb[j][bytes]) & mask) != 0) continue;
			count++;
		}
		if (count >= min_repeats) return (int)r;
	}
	return -1;
}

int ism_slice_ppm(const ism_pulse_data_t *p, uint16_t short_us, uint16_t long_us, uint16_t reset_us, uint16_t gap_limit_us, ism_bitbuf_t *out)
{
	ism_bitbuf_clear(out);
	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	uint16_t thr = (uint16_t)(((uint32_t)short_us + long_us) / 2u);
	uint16_t min_gap = (uint16_t)(short_us / 2u);
	for (uint16_t i = 0; i < np; i++) {
		uint16_t g = p->gap[i];
		if (g < min_gap) {
			ism_bitbuf_add_row(out);
			continue;
		}
		if (reset_us && g > reset_us) {
			ism_bitbuf_add_row(out);
			continue;
		}
		if (gap_limit_us && g > gap_limit_us) {
			ism_bitbuf_add_row(out);
			continue;
		}
		ism_bitbuf_add_bit(out, g >= thr ? 1 : 0);
	}
	if (out->num_rows && out->bits_per_row[out->num_rows - 1] == 0) out->num_rows--;
	return (int)out->num_rows;
}

int ism_slice_ppm_period(const ism_pulse_data_t *p, uint16_t nom_mark_us, uint16_t short_us, uint16_t long_us, uint16_t reset_us, uint16_t gap_limit_us, ism_bitbuf_t *out)
{
	ism_bitbuf_clear(out);
	uint16_t np = p->num_pulses > ISM_MAX_PULSES ? ISM_MAX_PULSES : p->num_pulses;
	uint16_t thr = (uint16_t)(((uint32_t)short_us + long_us) / 2u);
	uint16_t min_gap = (uint16_t)(short_us / 2u);
	for (uint16_t i = 0; i < np; i++) {
		uint32_t g = p->gap[i];
		uint32_t w = p->pulse[i];
		// Compensate mark stretching (slow envelope decay stealing time from the following gap)
		if ((!reset_us || g < reset_us) && w > nom_mark_us && w < (uint32_t)long_us + nom_mark_us) {
			g += (w - nom_mark_us);
		}
		if (g < min_gap) {
			ism_bitbuf_add_row(out);
			continue;
		}
		if (reset_us && g > reset_us) {
			ism_bitbuf_add_row(out);
			continue;
		}
		if (gap_limit_us && g > gap_limit_us) {
			ism_bitbuf_add_row(out);
			continue;
		}
		ism_bitbuf_add_bit(out, g >= thr ? 1 : 0);
	}
	if (out->num_rows && out->bits_per_row[out->num_rows - 1] == 0) out->num_rows--;
	return (int)out->num_rows;
}

int ism_slice_pwm(const ism_pulse_data_t *p, uint16_t short_us, uint16_t long_us, uint16_t sync_us, uint16_t reset_us, uint16_t gap_limit_us, ism_bitbuf_t *out)
{
	ism_bitbuf_clear(out);
	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	uint16_t thr = (uint16_t)(((uint32_t)short_us + long_us) / 2u);
	uint16_t sync_lo = (uint16_t)((uint32_t)sync_us * 3u / 4u);
	uint16_t sync_hi = (uint16_t)((uint32_t)sync_us * 5u / 4u);
	for (uint16_t i = 0; i < np; i++) {
		uint16_t w = p->pulse[i];
		uint16_t g = p->gap[i];
		if (sync_us && w >= sync_lo && w <= sync_hi) {
			ism_bitbuf_add_row(out);
		} else {
			ism_bitbuf_add_bit(out, w >= thr ? 1 : 0);
		}
		if ((reset_us && g > reset_us) || (gap_limit_us && g > gap_limit_us)) {
			ism_bitbuf_add_row(out);
		}
	}
	if (out->num_rows && out->bits_per_row[out->num_rows - 1] == 0) out->num_rows--;
	return (int)out->num_rows;
}

int ism_slice_mc_zerobit(const ism_pulse_data_t *p, uint16_t short_us, uint16_t reset_us, ism_bitbuf_t *out)
{
	ism_bitbuf_clear(out);
	if (!short_us || short_us > 20000u) return 0;
	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	uint16_t tol = (uint16_t)((uint32_t)short_us * 42u / 100u);
	uint16_t s_lo = (uint16_t)(short_us - tol), s_hi = (uint16_t)(short_us + tol);
	uint16_t l_lo = (uint16_t)(2u * short_us - tol), l_hi = (uint16_t)(2u * short_us + tol);
	uint32_t time_since_last = 0;

	for (uint16_t i = 0; i < np; i++) {
		uint16_t w = p->pulse[i];
		uint16_t g = p->gap[i];

		// Rising-to-falling (pulse)
		time_since_last += w;
		if (time_since_last >= s_lo && time_since_last <= s_hi) {
			// Half-bit transition: wait for next edge
		} else if (time_since_last >= l_lo && time_since_last <= l_hi) {
			// Full-bit transition: falling edge = 1
			ism_bitbuf_add_bit(out, 1);
			time_since_last = 0;
		} else {
			if (w >= s_lo && w <= s_hi) {
				ism_bitbuf_add_bit(out, 0);
				time_since_last = 0;
			} else if (w >= l_lo && w <= l_hi) {
				ism_bitbuf_add_bit(out, 1);
				time_since_last = (time_since_last > l_hi) ? short_us : 0;
			} else {
				ism_bitbuf_add_row(out);
				time_since_last = 0;
			}
		}

		// Falling-to-rising (gap)
		if (reset_us && g > reset_us) {
			ism_bitbuf_add_row(out);
			time_since_last = 0;
		} else {
			time_since_last += g;
			if (time_since_last >= l_lo && time_since_last <= l_hi) {
				// Rising edge after 2*short_us = 0
				ism_bitbuf_add_bit(out, 0);
				time_since_last = 0;
			} else if (g >= l_lo && g <= l_hi) {
				ism_bitbuf_add_bit(out, 0);
				time_since_last = (time_since_last > l_hi) ? short_us : 0;
			} else if (time_since_last > l_hi) {
				ism_bitbuf_add_row(out);
				time_since_last = 0;
			}
		}
	}
	if (out->num_rows && out->bits_per_row[out->num_rows - 1] == 0) out->num_rows--;
	return (int)out->num_rows;
}

int ism_slice_pcm(const ism_pulse_data_t *p, uint16_t bit_us, uint16_t reset_us, ism_bitbuf_t *out)
{
	ism_bitbuf_clear(out);
	if (!bit_us) return 0;
	uint16_t np = p->num_pulses;
	if (np > ISM_MAX_PULSES) np = ISM_MAX_PULSES;
	for (uint16_t i = 0; i < np; i++) {
		uint32_t m_bits = ((uint32_t)p->pulse[i] + bit_us / 2u) / bit_us;
		if (m_bits == 0) m_bits = 1;
		if (m_bits > 64) m_bits = 64;
		for (uint32_t k = 0; k < m_bits; k++) ism_bitbuf_add_bit(out, 1);

		uint16_t g = p->gap[i];
		if (reset_us && g > reset_us) {
			ism_bitbuf_add_row(out);
		} else {
			uint32_t s_bits = ((uint32_t)g + bit_us / 2u) / bit_us;
			if (s_bits == 0) s_bits = 1;
			if (s_bits > 64) s_bits = 64;
			for (uint32_t k = 0; k < s_bits; k++) ism_bitbuf_add_bit(out, 0);
		}
	}
	if (out->num_rows && out->bits_per_row[out->num_rows - 1] == 0) out->num_rows--;
	return (int)out->num_rows;
}

uint8_t ism_crc8(const uint8_t *msg, unsigned nbytes, uint8_t poly, uint8_t init)
{
	uint8_t rem = init;
	for (unsigned i = 0; i < nbytes; i++) {
		rem ^= msg[i];
		for (int b = 0; b < 8; b++) {
			rem = (rem & 0x80u) ? (uint8_t)((rem << 1) ^ poly) : (uint8_t)(rem << 1);
		}
	}
	return rem;
}

uint16_t ism_crc16_ccitt(const uint8_t *msg, unsigned nbytes, uint16_t init)
{
	uint16_t crc = init;
	for (unsigned i = 0; i < nbytes; i++) {
		crc ^= (uint16_t)msg[i] << 8;
		for (int b = 0; b < 8; b++) {
			crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
		}
	}
	return crc;
}

uint8_t ism_lfsr_digest8(const uint8_t *msg, unsigned nbytes, uint8_t gen, uint8_t key)
{
	uint8_t sum = 0;
	for (unsigned k = 0; k < nbytes; k++) {
		uint8_t data = msg[k];
		for (int i = 7; i >= 0; i--) {
			if ((data >> i) & 1u) sum ^= key;
			uint8_t r = key & 1u;
			key = (uint8_t)(key >> 1);
			if (r) key ^= gen;
		}
	}
	return sum;
}

uint8_t ism_rev8(uint8_t x)
{
	x = (uint8_t)(((x & 0xF0u) >> 4) | ((x & 0x0Fu) << 4));
	x = (uint8_t)(((x & 0xCCu) >> 2) | ((x & 0x33u) << 2));
	x = (uint8_t)(((x & 0xAAu) >> 1) | ((x & 0x55u) << 1));
	return x;
}
