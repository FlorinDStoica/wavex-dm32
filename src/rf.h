// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: the FD6818 receiver (rf.c) and the RDA5807 broadcast FM receiver (bcast.c)
#pragma once
#include <stdint.h>

typedef struct {
	char section;		// 'A' classic RF section, 'B' newer, '-' no lock
	uint16_t chip_id;	// register 0 after a reset: 0x4819 FD6818, 0x4829 FD6818B
	uint32_t hz;
	uint8_t am;		// the air band: AM
	uint8_t open;		// squelch open, the speaker playing
	uint8_t noise;		// the chip's noise reading (larger = more noise)
	uint16_t rssi_raw;
	int16_t dbm;
	int16_t quiet;		// 1.1.3: this radio's quiet-channel reading here (dBm), 0 until read
	uint32_t pll_fail;	// key-ups refused: the synthesizer didn't lock
	uint32_t pa_keys;	// 1.1.2 diag: DMR / digital bursts the PA was keyed for
	uint8_t carrier;	// 1.2.1: a signal is there (the squelch's own decision, before the tone or code is asked)
	uint16_t sub;		// 1.2.1: the chip's status word (0x0C) at the last look, with a receive tone or code set
	uint16_t sub_n, sub_found, sub_tail;	// looks with a carrier since the tune, and how many had "found" / "tail"
	uint16_t ste_n;		// 1.7: times the squelch shut at once on a carrier that went (no tail of noise)
} rf_status_t;
extern rf_status_t rf;

void rf_init(void);
void rf_tune(uint32_t hz, int wide, uint16_t ctcss_x10);	// receive; 108-136 MHz is AM
void rf_tune_tone(uint32_t hz, int wide, uint16_t ctcss_x10, uint16_t dcs);	// dcs: octal code, bit 15 inverted
void rf_poll(int sq);			// the signal, the squelch, the speaker (every 20 ms)
void rf_mute(int m);
void rf_dcs_probe(uint16_t code);	// 1.8: the Tone finder: the chip's DCS decoder on this code (0 off)
void rf_sub_scan(int on);		// 1.8 test7: the chip's own tone / code scan (Tone finder)
int rf_sub_scan_read(uint16_t *v);	// 1 CTCSS (0.1 Hz), 2 DCS (low 12 bits of the word), 0 nothing
int rf_dcs_probe_read(void);		// 1 the code as named, -1 upside down, 0 not known
void rf_peek_mute(int on);	// 1.7: a look at a digital channel on FM (scan, dual watch): the squelch works, the speaker stays off
void rf_decode(int on);			// audio to the HR_C7000 for the APRS / pager decoders			// hold the speaker off (broadcast FM, scope)
int rf_level(void);			// one signal reading in dBm
int rf_quiet_dbm(void);			// 1.1.3: the quiet-channel reading at this frequency (0: not read yet)
void rf_quick_tune(uint32_t hz);	// retune for a scope sample
uint16_t rf_reg(uint8_t r);
int rf_tx_on(uint32_t hz, int wide, int power, int tone, uint16_t value);	// FM transmit; 0 if refused
int rf_tx_tail(void);			// 1.2.1: a DCS transmission: the 134.4 Hz turn-off code on (1: the caller keeps the carrier 180 ms)
void rf_sub_peek(void);			// 1.2.1: a look at the tone / code flags between rf_poll passes
// Transmit range, as the installer set it (WXTXPOL in the image): 0 ham + GMRS (default), 1 listen only, 2 the radio's
// full factory range. Digital modes are ham-only in mode 0 (they aren't allowed on GMRS).
int tx_policy(void);
int tx_policy_ok(uint32_t hz, int digital);
void rf_tx_off(void);
const char *rf_tx_why(uint32_t hz, int digital);	// why a transmission there is refused, in words (two lines)
int rf_transmitting(void);
void rf_vox_listen(int on);		// 1.1.3: the mic to the codec while the receiver is quiet (VOX)
int rf_mic_level(void);			// 1.1.3: the FD6818's mic amplitude while transmitting FM, else -1
uint16_t rf_tx_drive(void);
void rf_dmr(int on, uint32_t rx_hz);		// the FD6818 in its DMR set-up on rx_hz, or back to FM
void rf_dmr_tx_setup(uint32_t tx_hz, int power);
void rf_dmr_b_reset(void);
void rf_dmr_b_set(int af_stock, int afc_on);	// 1.3: the newer RF section's DMR receive set-up (audio output, frequency control)
int rf_dmr_b_af(void);			// 1: the audio comes the classic way up (the modem's receive inversion set)
int rf_dmr_level(void);			// dBm now, in the DMR set-up (-160: not in it, or transmitting)
int rf_dmr_key(int on);
void rf_am(int on);			// 1.1.3: the next tune receives AM (a channel set to AM)
void rf_ssb(int on);			// the next tune receives SSB (VFO Mode SSB)	// 1: keyed (the PLL locked, PA on)			// per burst, from the modem interrupts

// Broadcast FM
int bcast_probe(void);			// the chip's ID (0x58xx) or 0 if it doesn't answer
int bcast_on(uint32_t khz);		// power on and tune; 0 if the chip didn't answer
void bcast_off(void);
void bcast_tune(uint32_t khz);
void bcast_af_tune(uint32_t khz);	// EA7JRS: an AF of the same station: its RDS name and lists kept
void bcast_deemph50(int on50);		// EA7JRS: 50 us de-emphasis (Regions 1 and 3) from the next power-on
int bcast_rssi(void);			// EA7JRS: the signal now (0-127), -1 off
void bcast_seek(int up);
void bcast_volume(int v);		// 0..15
// status: the frequency it's on (after a seek), the signal 0..127, stereo, seek done
const char *bcast_call(void);		// the station's call letters from its RDS PI code (US), or ""
uint16_t bcast_pi(void);		// 1.3: the PI code itself, 0 until known
uint32_t rf_rx_max(void);		// the top of receive: 740 MHz, or 1300 MHz with Wide receive on (experimental)
void rf_wide_rx(int on);
void rf_trim_ppm(int ppm);		// the reference trim, -5..+5 ppm (receive and FM transmit tuning)
void rf_trim_tenths(int t);		// 1.5 (#67): the same in 0.1 ppm, -50..+50
void rf_fm_rx_db(int db);		// 1.5 (#76): FM / AM receive audio, -6..+6 dB (0: the section's own)
void rf_atten(int on);			// 1.5: Hunt's attenuator: the band LNA off (strong signals close by)
int rf_atten_on(void);
void rf_cb_fm(int on);			// 1.1.3: CB in FM instead of AM
void rf_cb_am_uk(int on);		// EA7JRS: CB in AM up to 27.995 MHz (the UK's 27/81 channels too)
int rf_is_air(uint32_t hz);		// 1.3.1: 108-136 MHz
void rf_cb_auto(int on);		// 1.8: 1 = CB is AM by the CB band setting (VFO), 0 = the channel's own mode
int rf_is_am(uint32_t hz);		// AM here: the air band and CB (26.965-27.405)
int bcast_rds(const char **ps, const char **rt);	// the station's RDS name and text (1: new)
void bcast_rds_counts(uint16_t *groups, uint16_t *clean);	// 1.5: RDS groups heard since the tune, and the usable ones
int bcast_status(uint32_t *khz, int *rssi, int *stereo, int *done);
void rf_sleep(int on);			// battery saver: the receiver naps (1), wakes (0; then retune)
int rf_napping(void);
void rf_counter(int on);		// Freq counter (experimental)
int rf_counter_read(uint32_t *r0d, uint32_t *r0e);

// Narrowband 400-406 MHz Radiosonde RX on FD6818
void rf_nb_rx(uint32_t hz, int is_fsk, int wide_25k);
void rf_nb_stop(void);
int  rf_nb_rssi_dbm(void);
uint16_t rf_nb_rssi_raw(void);

// Narrowband 433.92 MHz ISM OOK/ASK/2-FSK RX on FD6818
void rf_ism_rx(uint32_t hz, int is_fsk, int wide_25k);
void rf_ism_stop(void);
int  rf_ism_rssi_dbm(void);
uint16_t rf_ism_rssi_raw(void);
int      rf_ism_raw_to_dbm(uint16_t raw);
uint16_t rf_ism_dbm_to_raw(int dbm);
