// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: 400-406 MHz narrowband (<= 25 kHz) multi-protocol radiosonde RX.
#pragma once
#include <stdint.h>

typedef enum {
	SONDE_RS41   = 0,	// Vaisala RS41-SG/SGP/SGM/NG & RD41 (GFSK 4800, 12.5k)
	SONDE_RS92   = 1,	// Vaisala RS92-SGP & RD94 (GFSK-MC 2400, 12.5k)
	SONDE_DFM    = 2,	// Graw DFM17 / DFM09 / DFM06 / PS-15 (GFSK-MC 2500, 12.5k)
	SONDE_M10    = 3,	// Meteomodem M10 (GFSK-MC 9600c, 25k)
	SONDE_M20    = 4,	// Meteomodem M20 (GFSK-MC 9600c, 25k)
	SONDE_IMET4  = 5,	// InterMet iMet-4 / iMet-1 (AFSK 1200, 12.5k)
	SONDE_IMET54 = 6,	// InterMet iMet-54 / iMet-50 (GFSK 4800, 12.5k)
	SONDE_LMS6   = 7,	// Lockheed Martin LMS6-403 (GFSK 4800 + Viterbi/RS, 12.5k)
	SONDE_MRZ    = 8,	// Meteo-Radiy MRZ-H1 / MP3-H1 (FSK-MC 2400, 12.5k)
	SONDE_WXR301 = 9,	// Weathex WxR-301 / 301D (FSK 4800, 12.5k)
	SONDE_MTS01  = 10,	// Meteosis MTS01 (GFSK 1200, 12.5k)
	SONDE_CF06   = 11,	// Changfeng CF-06 / GTH6 (GFSK 2400, 12.5k)
	SONDE_SRSC50 = 12,	// Meteolabor SRS-C50 (FSK 2400, 12.5k)
	SONDE_COUNT  = 13
} sonde_type_t;

typedef struct {
	const char *name;	// full menu label
	const char *badge;	// short badge
	const char *mod;	// "GFSK", "FSK", "AFSK"
	uint16_t    baud_bps;	// nominal symbol/chip rate
	uint8_t     wide_25k;	// 0 = 12.5 kHz IF (wb=0), 1 = 25 kHz IF (wb=1)
	uint32_t    def_hz;	// default frequency in 400-406 MHz
} sonde_profile_t;

#define SONDE_HIST_N 10

typedef struct {
	sonde_type_t type;
	char     id[16];		// sonde serial ID
	char     subtype[12];		// e.g., "RS41-SG", "DFM17", "M20", "iMet-4"
	uint16_t frame_num;		// sequence counter
	int32_t  lat_e5;		// degrees * 1e5
	int32_t  lon_e5;		// degrees * 1e5
	int32_t  alt_m;			// WGS84 altitude in meters
	int16_t  climb_cm_s;		// vertical speed in cm/s
	uint16_t speed_cm_s;		// horizontal ground speed in cm/s
	int16_t  temp_c_x10;		// sensor temp 0.1 C (-32768 if N/A)
	uint8_t  humidity;		// 0..100 % (0xFF if N/A)
	uint16_t pressure_x10;		// hPa * 10 (0 if N/A)
	uint16_t batt_mv;		// sonde battery in mV (0 if N/A)
	uint8_t  sats;			// GPS satellites used
	uint8_t  fix_ok;		// 1 if valid GPS position decoded
	uint8_t  crc_ok;		// 1 if frame/subframe CRC/FEC passed
	int16_t  rssi_dbm;		// live RSSI at decode time
	uint32_t ts_ms;			// millis() of last valid frame
	uint32_t freq_hz;		// tuned frequency at decode time (Hz)
	uint16_t rx_count;		// merged frame counter for this history entry
	uint8_t  ts_h;			// local hour (0..23) when ts_valid == 1
	uint8_t  ts_m;			// local minute (0..59)
	uint8_t  ts_s;			// local second (0..59)
	uint8_t  ts_valid;		// 1 if wall-clock time stamped by UI
} sonde_data_t;

typedef struct {
	uint8_t      active;
	sonde_type_t type;
	uint32_t     freq_hz;		// 400000000..406000000 Hz
	uint32_t     step_hz;		// 1000 Hz, 10000 Hz, or 100000 Hz
	int16_t      rssi_dbm;
	uint32_t     syncs;
	uint32_t     frames_ok;
	uint32_t     frames_bad;
	uint8_t      seq;
	int32_t      max_alt_m;		// peak altitude observed for current sonde (burst detection)
	uint8_t      burst;		// 1 if balloon burst / descent detected after ascent
	sonde_data_t cur;
	uint8_t      hist_n;			// valid entries in hist[] (0..SONDE_HIST_N)
	uint8_t      hist_seq;			// increments on every history push/update/clear
	sonde_data_t hist[SONDE_HIST_N];	// newest at hist[0]
} sonde_state_t;

extern const sonde_profile_t sonde_profiles[SONDE_COUNT];
extern sonde_state_t sonde_st;

void sonde_enter(sonde_type_t type, uint32_t hz);
void sonde_leave(void);
void sonde_set_type(sonde_type_t type);
void sonde_set_freq(uint32_t hz);
void sonde_step_freq(int dir);
void sonde_rx_samples(const int16_t *pcm, int n);
void sonde_tick(uint32_t ms);
void sonde_clear_history(void);

// Pure frame decoders exposed for unit testing
int  sonde_decode_rs41_frame(const uint8_t frame[320], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_rs92_frame(const uint8_t frame[240], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_dfm_frame(const uint8_t frame[33], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_m10_frame(const uint8_t frame[101], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_m20_frame(const uint8_t frame[70], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_imet4_pkt(const uint8_t *pkt, int len, int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_imet54_frame(const uint8_t frame[64], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_lms6_frame(const uint8_t block[255], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_mrz_frame(const uint8_t frame[47], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_wxr301_frame(const uint8_t frame[48], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_mts01_frame(const uint8_t frame[42], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_cf06_frame(const uint8_t frame[48], int16_t rssi_dbm, sonde_data_t *out);
int  sonde_decode_srsc50_frame(const uint8_t frame[44], int16_t rssi_dbm, sonde_data_t *out);
