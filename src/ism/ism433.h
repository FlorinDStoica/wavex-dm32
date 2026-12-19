// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: narrowband 433.92 MHz ism433 RX/TX subsystem (<= 25 kHz IF bandwidth).
#pragma once
#include <stdint.h>

typedef enum {
	ISM_MOD_OOK  = 0,	// On-Off Keying (AM envelope)
	ISM_MOD_ASK  = 1,	// Amplitude Shift Keying (AM envelope)
	ISM_MOD_2FSK = 2,	// Narrowband 2-FSK (dev <= 12 kHz, baud <= 19.2 kbps)
} ism_mod_t;

typedef enum {
	ISM_DEC_NONE           = 0,
	ISM_DEC_NEXUS          = 1,	// nexus.c (OOK_PPM, 36-bit weather)
	ISM_DEC_OREGON_V21     = 2,	// oregon_scientific.c v2.1 (OOK_MC_ZEROBIT)
	ISM_DEC_ACURITE_606TX  = 3,	// acurite.c 606TX (OOK_PPM, 32-bit)
	ISM_DEC_ACURITE_592TXR = 4,	// acurite.c 592TXR/Tower (OOK_PWM, 56-bit)
	ISM_DEC_LACROSSE_TX141 = 5,	// lacrosse_tx141x.c (OOK_PWM, 40-bit)
	ISM_DEC_EV1527         = 6,	// generic_remote.c EV1527/PT2262 (OOK_PWM, 24-bit)
	ISM_DEC_FSK_NB         = 7,	// Narrowband 2-FSK weather (TX35/WH1080/WH31E)
	ISM_DEC_PROLOGUE       = 8,	// prologue.c / Alecto / Rubicson (OOK_PPM, 36-bit)
	ISM_DEC_RAW            = 9,	// Generic OOK/ASK raw pulse timing fallback
	ISM_DEC_ALL            = 0xFF	// Try all enabled OOK decoders on 433.92 MHz
} ism_dec_id_t;

// Compact TX frame template for each channel profile
typedef struct {
	uint8_t  bytes[12];
	uint8_t  bit_len;
	uint8_t  repeats;	// default frame repeats (e.g., 4..6)
	uint16_t gap_us;	// inter-frame quiet gap in us (e.g., 10000)
} ism_tx_tpl_t;

// Fixed narrowband channel profile (<= 25 kHz BW, no wide scan)
typedef struct {
	char         name[17];
	uint32_t     freq_hz;		// fixed tuned frequency (400-470 MHz UHF)
	ism_mod_t    mod_type;		// OOK / ASK / 2-FSK
	uint16_t     dev_hz;		// 0 for OOK/ASK; <= 12000 Hz for 2-FSK
	uint16_t     baud_bps;		// nominal bit rate (<= 19200 bps)
	ism_dec_id_t decoder_id;	// primary decoder or ISM_DEC_ALL
	uint8_t      fast_cap;		// 1: prefer Timer 3 high-rate capture (pulses < 250 us)
	ism_tx_tpl_t tx_tpl;		// default TX test/demo frame template
} ism_chan_t;

// Compact decoded telemetry output (replaces ISM433 data_t)
typedef struct {
	char     model[20];		// e.g., "Nexus-TH", "Oregon-THGR122N", "EV1527"
	uint32_t id;			// sensor / remote ID
	uint8_t  channel;		// sensor channel (1..3, 0 if N/A)
	int16_t  temp_c_x10;		// temperature in 0.1 C; ISM_TEMP_NA (-32768) if N/A
	uint8_t  humidity;		// 0..100 %; ISM_HUM_NA (0xFF) if N/A
	uint8_t  battery_ok;		// 1 OK, 0 low, ISM_BATT_NA (0xFF) N/A
	char     state[16];		// e.g., "KEY 0x1", "OK", "SYNC"
	uint8_t  raw[12];		// raw decoded payload bytes
	uint8_t  raw_bits;		// number of valid bits in raw[]
	uint8_t  crc_ok;		// 1 valid CRC/checksum, 0 unverified/repeat-only
	int16_t  rssi_dbm;		// RSSI at packet end (dBm)
	uint32_t ts_ms;			// millis() timestamp
	ism_dec_id_t dec_id;		// decoder that produced this result
	uint16_t rx_count;		// duplicate burst counter
	uint32_t freq_hz;		// tuned frequency at decode time (Hz)
	uint8_t  ts_h;			// local hour (0..23) when ts_valid == 1
	uint8_t  ts_m;			// local minute (0..59)
	uint8_t  ts_s;			// local second (0..59)
	uint8_t  ts_valid;		// 1 if wall-clock time stamped by UI
} ism_result_t;

// TX modulator symbol: {duration_us, level}
typedef struct {
	uint16_t duration_us;		// 50..65000 us
	uint8_t  level;			// OOK: 0=off, 1=on; 2-FSK: 0=f-dev, 1=f+dev
} ism_sym_t;

#define ISM_TEMP_NA   (-32768)
#define ISM_HUM_NA    0xFF
#define ISM_BATT_NA   0xFF
#define ISM_HIST_N    10
#define ISM_MAX_SYMS  512

typedef struct {
	uint8_t  dec_mask;		// bit (dec_id - 1) enables each decoder (default 0xFF = all)
	uint8_t  tx_repeats;		// 1..10 (default 4)
	int8_t   tx_power;		// -1 = bench min (~100 mW), 0 = low (~1 W)
	int16_t  freq_trim_hz;		// -5000..+5000 Hz manual fine-tune per channel
	uint8_t  fast_cap_en;		// 0 = 8 kHz c7_tap + interp, 1 = Timer 3 fast RSSI/envelope
	uint8_t  ook_thr_mode;		// 0 = Auto adaptive, 1 = Fixed (-85 dBm)
	uint8_t  temp_f;		// 0 = C, 1 = F
	uint8_t  raw_fallback;		// 1 = show RAW-OOK unknown pulses in OOK ALL mode
} ism_cfg_t;

typedef struct {
	uint8_t  active;
	uint8_t  ch_idx;		// active index in ism_channels[]
	uint32_t freq_hz;		// active tuned frequency (Hz)
	uint8_t  tx_busy;		// 1 while Timer 3 TX modulator is running
	uint8_t  tx_rep_cur;		// current repeat index during TX
	uint8_t  tx_rep_tot;		// total repeats
	uint32_t rx_pulses;		// total pulses captured since tune
	uint32_t rx_packets;		// total frames delimited (> 10 ms gap)
	uint32_t rx_decoded;		// total frames decoded with valid CRC/match
	int16_t  rssi_dbm;		// live RSSI
	int16_t  rssi_peak_dbm;		// peak RSSI observed
	uint8_t  rssi_peak_valid;	// 1 if rssi_peak_dbm is valid
	uint8_t  hist_n;		// valid entries in hist[] (0..ISM_HIST_N)
	uint8_t  hist_seq;		// increments on every new decoded packet (UI redraw trigger)
	ism_result_t hist[ISM_HIST_N];	// newest at hist[0]
} ism_state_t;

extern const ism_chan_t ism_channels[];
extern const int ism_chan_count;
extern ism_cfg_t ism_cfg;
extern ism_state_t ism_st;

void ism433_enter(int ch_idx);
void ism433_leave(void);
void ism433_select_channel(int ch_idx);
void ism433_set_freq(uint32_t hz);
void ism433_rx_samples(const int16_t *pcm, int n);
void ism433_rx_rssi_sample(uint16_t raw, uint32_t dt_us);
void ism433_tick(uint32_t ms);
int  ism433_tx_template(void);		// encode & TX active channel's tx_tpl
int  ism433_tx_replay(int hist_idx);	// re-encode & TX hist[hist_idx]
void ism433_tx_abort(void);
void ism433_clear_history(void);

// Decoder & encoder entry points (src/ism/ism433_dec.c)
int  ism433_decode_pulses(const void *pulse_data, ism_dec_id_t filter, uint8_t dec_mask, uint16_t baud_bps, int16_t rssi_dbm, ism_result_t *out);
int  ism433_decode_raw_pulses(const void *pulse_data, int16_t rssi_dbm, ism_result_t *out);
int  ism433_decode_pulses_bb(const void *pulse_data, ism_dec_id_t filter, uint8_t dec_mask, uint16_t baud_bps, int16_t rssi_dbm, void *bitbuf, ism_result_t *out);
int  ism433_decode_raw_pulses_bb(const void *pulse_data, int16_t rssi_dbm, void *bitbuf, ism_result_t *out);
int  ism433_encode_frame(ism_dec_id_t dec_id, const uint8_t *raw, uint8_t raw_bits, uint16_t baud_bps, ism_sym_t *syms, int max_syms);
