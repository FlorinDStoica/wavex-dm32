// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: internal shared workspace and helpers for 400-406 MHz radiosonde decoders.
#pragma once
#include "sonde.h"
#include "../dvmem.h"

#define SONDE_RING_N   512
#define SONDE_MAX_FRM  320
#define SONDE_TEMP_NA  (-32768)
#define SONDE_HUM_NA   0xFF

typedef struct {
	int16_t  ring[SONDE_RING_N];
	uint32_t wr;
	int16_t  hist[8];
	uint8_t  frame[SONDE_MAX_FRM];
	uint8_t  ready_frame[SONDE_MAX_FRM];
	uint16_t ready_len;
	volatile uint8_t ready_type;	// 0 none, else (sonde_type_t + 1)

	// Shared demodulator state
	int      state, pol, bits, cand;
	int32_t  dc, lvl, best;
	uint32_t next_s, best_at;
	uint32_t phase_acc;

	union {
		struct {
			uint32_t serial;
			uint8_t  subtype_code;
			uint16_t frame_num;
			int32_t  lat_e5, lon_e5, alt_m;
			int16_t  climb_cm_s;
			uint16_t speed_cm_s;
			uint8_t  have_pos;
		} dfm;
		struct {
			int16_t  af_ring[16];
			uint8_t  af_wr;
			uint8_t  uart_st, uart_bits, uart_byte;
			uint16_t uart_acc;
			int16_t  last_temp_x10;
			uint8_t  last_hum;
			uint16_t last_pres_x10;
			int32_t  last_lat_e5, last_lon_e5, last_alt_m;
			uint8_t  last_sats, last_fix_ok;
			uint8_t  prev_mark;
		} imet4;
		struct {
			uint16_t pm[2][64];
			uint64_t hist_bits[64];
			uint8_t  coded[520];
		} lms6;
	} u;
} sonde_ws_t;

_Static_assert(sizeof(sonde_ws_t) <= DVMEM_N, "sonde_ws_t exceeds dvmem");

static inline sonde_ws_t *sonde_ws(void) { return (sonde_ws_t *)(void *)dvmem; }
static inline int32_t sonde_sat(const sonde_ws_t *ws, uint32_t i) { return ws->ring[i & (SONDE_RING_N - 1u)]; }

static inline uint16_t sonde_u16_le(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline int16_t  sonde_i16_le(const uint8_t *p) { return (int16_t)sonde_u16_le(p); }
static inline int32_t  sonde_i32_le(const uint8_t *p) { return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24)); }
static inline uint16_t sonde_u16_be(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static inline int16_t  sonde_i16_be(const uint8_t *p) { return (int16_t)sonde_u16_be(p); }
static inline int32_t  sonde_i32_be(const uint8_t *p) { return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]); }

uint16_t sonde_crc16_ccitt(const uint8_t *msg, unsigned nbytes, uint16_t init);
uint32_t sonde_isqrt_u32(uint32_t v);
void     sonde_ecef_to_wgs84(double x_m, double y_m, double z_m, int32_t *lat_e5, int32_t *lon_e5, int32_t *alt_m);
void     sonde_init_data(sonde_data_t *out, sonde_type_t type, const char *subtype, int16_t rssi_dbm);

// Per-family 24 kHz / 8 kHz demodulator push entry points
void sonde_rs41_push(sonde_ws_t *ws);
void sonde_rs92_push(sonde_ws_t *ws);
void sonde_dfm_push(sonde_ws_t *ws);
void sonde_modem_push(sonde_ws_t *ws);
void sonde_imet4_push_8k(sonde_ws_t *ws, const int16_t *pcm, int n);
void sonde_imet54_push(sonde_ws_t *ws);
void sonde_lms6_push(sonde_ws_t *ws);
void sonde_mrz_push(sonde_ws_t *ws);
void sonde_wxr301_push(sonde_ws_t *ws);
void sonde_mts01_push(sonde_ws_t *ws);
void sonde_cf06_push(sonde_ws_t *ws);
void sonde_srsc50_push(sonde_ws_t *ws);

// Stateful wrappers for DFM and iMet-4
int  sonde_dfm_decode_ws(sonde_ws_t *ws, int16_t rssi_dbm, sonde_data_t *out);
int  sonde_imet4_decode_ws(sonde_ws_t *ws, int16_t rssi_dbm, sonde_data_t *out);
