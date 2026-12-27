// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: zero-allocation bitbuffer and pulse_slicer ported from ISM433.
#pragma once
#include <stdint.h>

#define ISM_MAX_PULSES 512
#define ISM_MAX_ROWS   32
#define ISM_MAX_BYTES  24	// 192 bits per row

typedef struct {
	uint16_t num_pulses;
	uint16_t pulse[ISM_MAX_PULSES];	// mark duration in us
	uint16_t gap[ISM_MAX_PULSES];	// space duration in us (last gap >= 10000 us terminates)
} ism_pulse_data_t;

typedef struct {
	uint16_t num_rows;
	uint16_t bits_per_row[ISM_MAX_ROWS];
	uint8_t  bb[ISM_MAX_ROWS][ISM_MAX_BYTES];
} ism_bitbuf_t;

void ism_bitbuf_clear(ism_bitbuf_t *bb);
void ism_bitbuf_add_bit(ism_bitbuf_t *bb, int bit);
void ism_bitbuf_add_row(ism_bitbuf_t *bb);
void ism_bitbuf_invert(ism_bitbuf_t *bb);
int  ism_bitbuf_find_repeated_row(const ism_bitbuf_t *bb, int min_repeats, int min_bits);
int  ism_bitbuf_find_repeated_prefix(const ism_bitbuf_t *bb, int min_repeats, uint16_t match_bits, uint16_t max_bits);

int  ism_slice_ppm(const ism_pulse_data_t *p, uint16_t short_us, uint16_t long_us, uint16_t reset_us, uint16_t gap_limit_us, ism_bitbuf_t *out);
int  ism_slice_ppm_period(const ism_pulse_data_t *p, uint16_t nom_mark_us, uint16_t short_us, uint16_t long_us, uint16_t reset_us, uint16_t gap_limit_us, ism_bitbuf_t *out);
int  ism_slice_pwm(const ism_pulse_data_t *p, uint16_t short_us, uint16_t long_us, uint16_t sync_us, uint16_t reset_us, uint16_t gap_limit_us, ism_bitbuf_t *out);
int  ism_slice_mc_zerobit(const ism_pulse_data_t *p, uint16_t short_us, uint16_t reset_us, ism_bitbuf_t *out);
int  ism_slice_pcm(const ism_pulse_data_t *p, uint16_t bit_us, uint16_t reset_us, ism_bitbuf_t *out);

uint8_t  ism_crc8(const uint8_t *msg, unsigned nbytes, uint8_t poly, uint8_t init);
uint16_t ism_crc16_ccitt(const uint8_t *msg, unsigned nbytes, uint16_t init);
uint8_t  ism_lfsr_digest8(const uint8_t *msg, unsigned nbytes, uint8_t gen, uint8_t key);
uint8_t  ism_rev8(uint8_t x);
