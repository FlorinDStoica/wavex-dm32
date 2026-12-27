// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX DM-32: the FD6818 receiver. Three-wire bus on GPIO, receive set-up, squelch, signal level, CTCSS, air band AM
// and the speaker path. Receive only: the PA selects and the PA drive stay off here.
//
// Register values are the chip's working values on this radio (the FD6818 has no public datasheet; the tables match
// what the stock firmware writes and what other open firmware found on the DM-32).
#include "rf.h"
#include "hw.h"
#include "board.h"
#include "c7000.h"
#include "cal.h"

#define PIN_FD_CLK	0x07
#define PIN_FD_DATA	0x08
#define PIN_FD_CS	0x18
#define PIN_SPK_SRC	0x2F	// 1 = the FD6818's audio to the speaker
#define UHF_FROM	280000000u	// LNA / PA split
#define AIR_LO		108000000u
#define AIR_HI		136000000u

#define DAC		0x140F0000u
#define DAC_PD		REG(DAC + 0x00)
#define DAC_PD_MODE	REG(DAC + 0x04)
#define DAC_A		REG(DAC + 0x08)
#define DAC_B		REG(DAC + 0x0C)
#define DAC_C		REG(DAC + 0x10)

typedef struct { uint8_t r; uint16_t v; } rv_t;

// ---- the bus: CS low, 8-bit address (bit 7 = read), 16 data bits MSB first, sampled on the rising clock ----
static void clk(int v) { pin_set(PIN_FD_CLK, v); }
static void bits_out(uint32_t v, int n)
{
	pin_out(PIN_FD_DATA, 0);
	while (n--) {
		clk(0);
		pin_set(PIN_FD_DATA, (v >> n) & 1);
		delay_us(1);
		clk(1);
		delay_us(1);
	}
}
// 1.1.2: every frame with interrupts off. The DMR burst keying (rf_dmr_key) talks to the chip from the modem's
// interrupts; one landing inside a main-loop frame (the signal meter reads 0x67 every 20 ms) garbled both frames
static void fd_wr(uint8_t r, uint16_t v)
{
	uint32_t psr = irq_off();
	pin_set(PIN_FD_CS, 0);
	bits_out(((uint32_t)(r & 0x7F) << 16) | v, 24);
	clk(0);
	pin_set(PIN_FD_CS, 1);
	irq_restore(psr);
}
static uint16_t fd_rd(uint8_t r)
{
	uint32_t psr = irq_off();
	pin_set(PIN_FD_CS, 0);
	bits_out((r & 0x7Fu) | 0x80u, 8);
	clk(0);
	pin_input(PIN_FD_DATA);
	delay_us(2);
	uint16_t v = 0;
	for (int i = 0; i < 16; i++) {
		clk(0); delay_us(1);
		clk(1);
		v = (uint16_t)((v << 1) | (pin_get(PIN_FD_DATA) ? 1 : 0));
		delay_us(1);
	}
	clk(0);
	pin_set(PIN_FD_CS, 1);
	irq_restore(psr);
	return v;
}
static inline void fd_delay_fast(void)
{
	uint32_t t0 = board_ticks();
	while (board_ticks() - t0 < 28u) {}	// ~333 ns at 84 MHz (~1.3 MHz SCLK; safe for FD6818/FD6818B)
}
static void bits_out_fast(uint32_t v, int n)
{
	pin_out(PIN_FD_DATA, 0);
	while (n--) {
		clk(0);
		pin_set(PIN_FD_DATA, (v >> n) & 1);
		fd_delay_fast();
		clk(1);
		fd_delay_fast();
	}
}
static uint16_t fd_rd_fast(uint8_t r)
{
	uint32_t psr = irq_off();
	pin_set(PIN_FD_CS, 0);
	bits_out_fast((r & 0x7Fu) | 0x80u, 8);
	clk(0);
	pin_input(PIN_FD_DATA);
	fd_delay_fast();
	fd_delay_fast();
	uint16_t v = 0;
	for (int i = 0; i < 16; i++) {
		clk(0); fd_delay_fast();
		clk(1);
		v = (uint16_t)((v << 1) | (pin_get(PIN_FD_DATA) ? 1 : 0));
		fd_delay_fast();
	}
	clk(0);
	pin_set(PIN_FD_CS, 1);
	irq_restore(psr);
	return v;
}
static void fd_table(const rv_t *t, int n) { for (int i = 0; i < n; i++) fd_wr(t[i].r, t[i].v); }
#define N(t) ((int)(sizeof t / sizeof t[0]))

// ---- the two RF sections Baofeng has shipped: the classic one (A) and the newer one (B) ----
static const rv_t a_init[] = {
	{0x37,0x1D0F},{0x13,0x03BE},{0x12,0x037B},{0x11,0x027B},{0x10,0x007A},{0x14,0x0019},{0x49,0x2A38},
	{0x7B,0x8420},{0x48,0x33EF},{0x1F,0x5454},{0x25,0xC1BA},{0x77,0x88EF},{0x3E,0xA037},{0x13,0x037E},
	{0x7D,0xE35E},{0x33,0xFE00},{0x34,0x0009},{0x33,0xFC00},{0x34,0x0019},{0x10,0x007A},{0x11,0x027B},
	{0x12,0x037B},{0x13,0x03BE},{0x14,0x0019},{0x1F,0x5454},{0x30,0xBFF1},{0x37,0x1D1F},{0x3E,0xA037},
	{0x47,0x0100},{0x48,0xBBBF},{0x49,0x2A38},{0x4E,0x4708},{0x4F,0x302F},{0x52,0x028F},{0x7B,0x8420},
};
static const rv_t a_post[] = {
	{0x47,0x0000},{0x13,0x037E},{0x47,0x6042},{0x7E,0x302E},{0x2B,0xC000},{0x43,0x3028},{0x78,0x6968},
	{0x30,0x0000},{0x38,0xBA00},{0x39,0x00DB},{0x32,0x0244},{0x07,0x0470},{0x07,0x21CE},{0x51,0x0000},
	{0x3F,0x0000},{0x37,0x1F0F},{0x30,0x0000},{0x30,0xBFF1},{0x47,0x6042},{0x48,0xBBBF},
};
static const rv_t a_fm[] = {
	{0x31,0x0000},{0x42,0x6F5A},{0x2A,0x7400},	// as the stock FM set-up (OpenDM32 / OpenDMR have the same three)
	{0x30,0x0000},{0x13,0x037E},{0x47,0x0140},{0x7E,0x302E},{0x2B,0xC000},{0x43,0x3028},{0x07,0x0470},
	{0x07,0x21CE},{0x51,0x0000},{0x3F,0x0000},{0x37,0x1F0F},{0x30,0x0000},{0x30,0xBFF1},{0x47,0x0140},
	{0x48,0xBBBF},
};
static const rv_t b_init[] = {
	{0x37,0x9D1F},{0x13,0x03DF},{0x12,0x03DB},{0x11,0x033A},{0x10,0x0318},{0x14,0x0210},{0x19,0x1041},
	{0x1C,0x0422},{0x1D,0x2AAB},{0x1E,0x4C58},{0x1F,0x165A},{0x25,0x6DBA},{0x28,0x0A40},{0x29,0xAA00},
	{0x2A,0x6600},{0x2C,0x0022},{0x2F,0x9890},{0x3A,0x9A7C},{0x3E,0x94C6},{0x3F,0x07FE},{0x40,0x34F0},
	{0x46,0x6050},{0x48,0xB386},{0x49,0x2A32},{0x4A,0x5430},{0x4D,0xA015},{0x4F,0x2A28},{0x53,0x2028},
	{0x73,0x6681},{0x77,0x88EF},{0x7B,0x73DC},{0x7E,0x303E},{0x4C,0xE520},{0x4E,0x1F10},{0x36,0x003F},
};
static const rv_t b_tail[] = { {0x21,0x06D8}, {0x24,0x8C7E} };
static const rv_t b_fm[] = { {0x30,0x0000},{0x32,0x0244},{0x47,0x0140},{0x48,0xB386},{0x7E,0x302E},{0x2B,0xC000} };
// the 16-entry gain table both sections load into 0x09
static const uint16_t gain09[16] = { 0x006F,0x106B,0x2067,0x3062,0x4050,0x5047,0x603A,0x702C,
	0x8041,0x9037,0xA025,0xB017,0xC0E4,0xD0CB,0xE0B5,0xF09F };

// Band words (0x1A, 0x40) for section A, by frequency in 10 Hz units
static const struct { uint32_t from; uint16_t a, b; } bands[] = {
	{73999999u,0x1F80,0x3AF0},{36999999u,0x2F50,0x39F0},{26000000u,0x9F30,0x385C},{18499999u,0x3F48,0x38F0},
	{12399999u,0xAF28,0x375C},{9299999u,0x4F44,0x37F0},{6199999u,0xBF24,0x365C},{4699999u,0x5F42,0x36F0},
	{3099999u,0xCF22,0x355C},{2399999u,0x6F41,0x35F0},{1599999u,0xDF21,0x345C},
};

// AM gain steps for 0x13, weakest first, with their attenuation in dB
static const struct { uint16_t w; int8_t db; } am_gain[] = {
	{0x000,-93},{0x008,-91},{0x010,-88},{0x001,-87},{0x009,-85},{0x011,-82},{0x002,-81},{0x00A,-79},{0x012,-76},
	{0x003,-75},{0x00B,-73},{0x013,-70},{0x004,-69},{0x00C,-67},{0x00D,-64},{0x01C,-61},{0x01D,-58},{0x01E,-55},
	{0x01F,-52},{0x03E,-50},{0x03F,-47},{0x05E,-45},{0x05F,-42},{0x07E,-40},{0x07F,-37},{0x09F,-34},{0x0BF,-32},
	{0x0DF,-30},{0x0FF,-28},{0x1DF,-26},{0x1FF,-24},{0x2BF,-23},{0x2DF,-21},{0x2FF,-19},{0x35E,-17},{0x35F,-14},
	{0x37E,-12},{0x37F,-9},{0x38F,-6},{0x3BF,-4},{0x3DF,-2},{0x3FF,0},
};
#define AM_TOP ((int)(sizeof am_gain / sizeof am_gain[0]) - 1)

static char section = '-';	// 'A', 'B' or '-' (no lock)
static uint32_t cur_hz;
static int cur_am, cur_wide, open_now, forced_mute;
static uint16_t cur_tone;
static uint8_t sq_over;	// polls the noise has been over the threshold while open (the squelch tail)
static int16_t sq_pk;		// 1.7: the level while open, its peak falling 3 dB a poll (the squelch tail: a carrier that went)
static int settle;		// readings to skip after a tune: the noise reading needs ~40 ms
static int am_i = AM_TOP, am_hold;
static uint16_t am_prev, saved_4a = 0xFFFF;
rf_status_t rf;

static void state_rx(void)
{
	if (section == 'B') { fd_wr(0x37, 0x9D1F); fd_wr(0x30, 0x0200); }
	fd_wr(0x30, 0xBFF1);
}

static int trim_t;			// 1.5 (#67): the trim in 0.1 ppm (it was whole ppm)
void rf_trim_ppm(int p) { trim_t = p * 10; }
void rf_trim_tenths(int t) { trim_t = t < -50 ? -50 : t > 50 ? 50 : t; }
static void set_freq(uint32_t hz)
{
	hz = (uint32_t)((int64_t)hz + (int64_t)hz * trim_t / 10000000);	// Settings > Freq trim (a crystal a little off)
	uint32_t f = (hz + 5) / 10;
	fd_wr(0x30, 0x0000);
	if (section == 'B') fd_wr(0x40, 0x34F0);
	else for (unsigned i = 0; i < sizeof bands / sizeof bands[0]; i++)
		if (f >= bands[i].from) { fd_wr(0x1A, bands[i].a); fd_wr(0x40, bands[i].b); break; }
	fd_wr(0x38, (uint16_t)(f & 0xFFFF));
	fd_wr(0x39, (uint16_t)(f >> 16));
}

// 1.5 (Nicola's #76: RX and TX audio set apart): Settings > FM > RX gain, -6..+6 dB on the FM (and AM) receive audio,
// in the FD6818's AF gains (0x48, as the chip family's: bits 11:10 a first stage of 0 / -6 / -12 / -18 dB, bits 9:4 a
// second of 0.5 dB steps). 0 dB leaves each section's own word. The digital modes write their own 0x48 (rf_dmr)
static int fm_rx_db;
static uint16_t af48(uint16_t base)
{
	if (!fm_rx_db) return base;
	int g1 = (base >> 10) & 3, g2 = (base >> 4) & 63, dac = base & 15, half = g2 + 2 * fm_rx_db;	// the second stage first
	while (half > 63 && g1 > 0) { g1--; half -= 12; }	// out of room: 6 dB less loss in the first stage
	while (half < 0 && g1 < 3) { g1++; half += 12; }
	if (half > 63) { dac += (half - 63 + 2) / 4; half = 63; }	// still out of room (section B starts at 0 dB there):
	if (half < 0) { dac -= (-half + 2) / 4; half = 0; }		// the DAC gain after them, about 2 dB a step
	dac = dac < 0 ? 0 : dac > 15 ? 15 : dac;
	return (uint16_t)((base & 0xF000u) | (uint16_t)(g1 << 10) | (uint16_t)(half << 4) | (uint16_t)dac);
}
static int dmr_mode;
static void fm_af(void) { fd_wr(0x48, af48(section == 'B' ? 0xB386 : 0xBBBF)); }	// (after the FM tables)
void rf_fm_rx_db(int db) { fm_rx_db = db; if (section == 'A' || section == 'B') { if (!dmr_mode) fm_af(); } }
static void load(char s)
{
	fd_wr(0x00, 0x8000);		// soft reset
	delay_ms(10);
	fd_wr(0x00, 0x0000);
	if (s == 'A') fd_table(a_init, N(a_init)); else fd_table(b_init, N(b_init));
	for (int i = 0; i < 16; i++) fd_wr(0x09, gain09[i]);
	if (s == 'A') { fd_table(a_post, N(a_post)); fd_table(a_fm, N(a_fm)); }
	else { fd_table(b_tail, N(b_tail)); fd_table(b_fm, N(b_fm)); }
	if (fm_rx_db) fd_wr(0x48, af48(s == 'B' ? 0xB386 : 0xBBBF));	// 1.5: Settings > FM > RX gain
}

static int locked(int ms)		// 0x0C bit 9: the synthesizer locked, three reads in a row
{
	int run = 0;
	for (int t = 0; t <= ms; t++) {
		if (fd_rd(0x0C) & 0x0200) { if (++run >= 3) return 1; } else run = 0;
		delay_ms(1);
	}
	return 0;
}
static int try_section(char s, int ms)
{
	section = s;
	load(s);
	set_freq(145000000);
	state_rx();
	return locked(ms);
}

static void pa_safe(void)
{
	pin_out(PIN_UHF_PA, 0);
	pin_out(PIN_VHF_PA, 0);
	DAC_B = 0;
}

// Decoders (APRS, pager) need the FD6818's audio on the HR_C7000's input all the time: then the speaker plays it
// through the HR_C7000 (its FM playback) instead of straight from the FD6818
static int decode_route;
// 1.1.3: VOX listening: the mic stays on the HR_C7000's codec (PTB14 = 0) while the speaker is off, so vox_samples()
// hears the mic. With PTB14 = 1 (the mic on the FD6818's analog path, as an idle receiver had it) the codec heard no mic,
// and VOX keyed on whatever the floating input read: on the newer radios it keyed after a PTT tap and never let go.
// 1.5: no longer used (rf_vox_listen isn't called): VOX reads the mic level on ADC channel 1 as the factory does, with
// the mic where an idle receiver has it
static int vox_route;
static int spk_last = -1, spk_route = -1, spk_vox = -1, spk_sec = -1;
static void speaker(int on)	// the receiver's audio to the speaker, amplifier on
{
	// 1.8 (GitHub #216: a click every few seconds in scan and dual watch): every retune and every look at side B
	// switched the speaker off again, with the audio switches, the codec and section B's gate written each time, though
	// it was off already. Now only a real change touches them
	if (on == spk_last && decode_route == spk_route && vox_route == spk_vox && section == spk_sec) return;
	spk_last = on; spk_route = decode_route; spk_vox = vox_route; spk_sec = section;
	if (!on) pin_out(PIN_AMP, 0);	// amplifier first, so the switch doesn't click
	if (decode_route) {
		pin_out(PIN_SPK_SRC, 0);
		pin_out(PIN_AUDIO_SEL, 1);
		c7_play(on);
		if (section == 'B') fd_wr(0x28, 0x0B40);
	} else {
		pin_out(PIN_SPK_SRC, on);
		pin_out(PIN_AUDIO_SEL, !on && !vox_route);
		if (section == 'B') fd_wr(0x28, on ? 0x0B40 : 0x0A40);	// section B's receive gate
	}
	if (on) pin_out(PIN_AMP, 1);
}
void rf_decode(int on)
{
	if (on == decode_route) return;
	int was = open_now;
	if (was) speaker(0);
	decode_route = on;
	if (on) c7_fm_rx(cur_wide); else c7_play(0);
	if (was) speaker(1); else speaker(0);
}

void rf_init(void)
{
	pa_safe();
	pin_out(PIN_VHF_LNA, 0);
	pin_out(PIN_UHF_LNA, 0);
	pin_out(PIN_AMP, 0);
	spk_last = -1;
	// DACs: A off, B (PA drive) at 0 and powered down for receive, C to its working value
	IO_DIPLEX2 &= ~(1u << 28);
	DAC_PD = 0x03;
	DAC_PD_MODE = 0x01;
	DAC_A = 0; DAC_B = 0; DAC_C = 0x06E2;
	pin_out(PIN_FD_CS, 1);
	pin_out(PIN_FD_CLK, 0);
	pin_out(PIN_VHF_LNA, 1);
	// Which chip: its ID after a reset (0x4819 the FD6818 of the classic section A, 0x4829 the FD6818B of the newer
	// section B), as the UV-32 build tells its chips apart; the lock test below only when the ID is neither or the
	// chip it names doesn't lock
	fd_wr(0x00, 0x8000); delay_ms(10); fd_wr(0x00, 0x0000);
	uint16_t id = fd_rd(0x00);
	rf.chip_id = id;
	char want = id == 0x4819 ? 'A' : id == 0x4829 ? 'B' : 0;
	if (want && try_section(want, 40)) section = want;
	// otherwise: A first; if only B locks, A is tried once more with a longer wait (B can lock either)
	else if (try_section('A', 20)) section = 'A';
	else if (try_section('B', 20)) { section = try_section('A', 60) ? 'A' : (try_section('B', 20) ? 'B' : '-'); }
	else { section = '-'; load('A'); }
	if (section == 'B') {
		fd_wr(0x7D, 0xE92C);
		fd_wr(0x33, (uint16_t)(fd_rd(0x33) & ~0x0202));
		fd_wr(0x34, (uint16_t)((fd_rd(0x34) & ~0x00F0) | 0x0010));
	}
	fd_wr(0x30, 0x0000);
	speaker(0);
	rf.section = section;
}

// SSB (receive only, as the UV-K5 firmwares and OpenDMR do it on this chip family): the AF output on the baseband
// demodulator (0x47 bits 11:8 = 5), the IF at zero (0x3D = 0), the narrowest filter, the AM gain steps for the level
static int cur_ssb, want_ssb;
static uint16_t saved_3d = 0xFFFF;
void rf_ssb(int on) { want_ssb = on; }
static int want_am;
void rf_am(int on) { want_am = on; }	// 1.1.3: the next tune receives AM whatever the frequency (a channel set to AM)
static void ssb_set(int on)
{
	if (on) {
		if (!cur_ssb) saved_3d = fd_rd(0x3D);
		fd_wr(0x3D, 0x0000);
		fd_wr(0x47, 0x6540);		// AF type 5: baseband
		fd_wr(0x43, 0x0048);
		am_i = AM_TOP; am_hold = 0; am_prev = 0;
	} else if (cur_ssb) {
		if (saved_3d != 0xFFFF) fd_wr(0x3D, saved_3d);
		fd_wr(0x13, section == 'B' ? 0x03DF : 0x037E);
		fd_wr(0x47, 0x0140);
	}
	cur_ssb = on;
}

static void am_set(int on)
{
	if (on) {
		if (!cur_am) saved_4a = fd_rd(0x4A);
		fd_wr(0x47, 0x6740);	// the AF output on the AM demodulator
		fd_wr(0x13, 0x03FF);
		fd_wr(0x4A, 0x5450);
		am_i = AM_TOP; am_hold = 0; am_prev = 0;
	} else if (cur_am) {
		fd_wr(0x13, section == 'B' ? 0x03DF : 0x037E);
		fd_wr(0x47, 0x0140);
		fd_wr(0x4A, saved_4a);
	}
	cur_am = on;
}

// ---- sub-audio (CTCSS / DCS) ----
// 1.2.1: both ways from the FD6818, as Baofeng's own firmware does it (read from DM32.NRF.01.049 and NRFB.01.050:
// tone set-up 0x300E20C, mode word 0x300DE1C, receive 0x300E318, transmit 0x300E50C / 0x300E58C, "found" 0x300EF10,
// "tail" 0x300EF6C, squelch state 0x300E630; OpenDMR sends its tones the same way, checked against an IC-705 and a
// repeater). Up to 1.2 the transmit tone and code came from the HR_C7000 (measured on another radio: DCS at 320 Hz
// deviation at most, never checked on a DM-32), the 0x51 level was a fixed 0x45, and "found" was taken as it read
// at one moment every 20 ms, with no hold.
static uint32_t dcs_word(uint16_t code)	// Golay (23,12): 9-bit code, marker 100, 11 parity bits
{
	uint32_t data = 0x800u | (code & 0x1FF), rem = data << 11;
	for (int b = 22; b >= 11; b--) if (rem & (1u << b)) rem ^= 0xC75u << (b - 11);
	return rem << 12 | data;
}
static uint16_t cur_dcs;	// receive DCS code (octal digits as a number, bit 15 = inverted), 0 none
static uint8_t sub_hold;	// rf_poll passes a tone or code found before still counts for
static uint8_t sub_seen;	// flags seen between two rf_poll passes (rf_sub_peek): bit 0 found, bit 1 tail
#define SUB_HOLD 15		// 15 x 20 ms: the stock firmware keeps "found" for 300 passes of its loop
static void sub_dcs(uint16_t d, uint16_t mode)
{
	uint32_t w = dcs_word(d & 0x1FF);
	fd_wr(0x07, 0x0AD7);		// tone detector 1 on 134.4 Hz: the turn-off code at the end of a transmission
	fd_wr(0x08, (uint16_t)(w & 0xFFF));
	fd_wr(0x08, (uint16_t)(0x8000 | ((w >> 12) & 0xFFF)));
	fd_wr(0x51, (uint16_t)(mode | cal_sub_level(1)));
}
static void sub_ctcss(uint16_t hz10)
{
	// 1.2.1: Hz x 20.64888 without leaving 32 bits (x 2064888 did for the tones from 210.7 Hz up: a wrong word)
	fd_wr(0x07, (uint16_t)(((uint32_t)hz10 * 206489u + 50000u) / 100000u));
	fd_wr(0x07, 0x21CE);		// tone detector 2 on 55 Hz: the other station's tail tone
	fd_wr(0x51, (uint16_t)(0x9000 | cal_sub_level(0)));
}
static void sub_none(void) { fd_wr(0x07, 0x0470); fd_wr(0x07, 0x21CE); fd_wr(0x51, 0x0000); }
// The receive tone or code: written before the receiver is switched on, as the stock firmware does it. A code to
// receive is 0x8000 | level, an inverted one 0xA000 | level, on both chips; the code's own flag says which was heard
static void rx_sub(uint16_t ctcss_x10, uint16_t dcs)
{
	if (dcs) sub_dcs(dcs, dcs & 0x8000 ? 0xA000 : 0x8000);
	else if (ctcss_x10) sub_ctcss(ctcss_x10);
	else sub_none();
	fd_wr(0x52, 0x028F);		// the detectors' thresholds; bit 15 (the transmit tail) off
	if (section == 'B') { fd_wr(0x2E, dcs ? 0x9608 : 0x8608); fd_wr(0x2F, dcs ? 0x9890 : 0x1890); }
	cur_tone = ctcss_x10; cur_dcs = dcs;
	sub_hold = 0; sub_seen = 0;
	rf.sub = 0; rf.sub_n = rf.sub_found = rf.sub_tail = 0;
}
#define SUB_FOUND(c) ((c) & (cur_dcs ? (cur_dcs & 0x8000 ? 0x8000 : 0x4000) : 0x0400))	// tone: bit 10; code: 14, inverted 15
#define SUB_TAIL(c)  ((c) & (cur_dcs ? 0x0400 : 0x0800))	// the 134.4 Hz turn-off code on a code channel, 55 Hz on a tone channel

static int wide_rx;
void rf_wide_rx(int on) { wide_rx = on; }
uint32_t rf_rx_max(void) { return wide_rx ? 1300000000u : 740000000u; }
static int cb_fm, cb_uk;
void rf_cb_fm(int on) { cb_fm = on; }		// 1.1.3: Settings > CB channels in FM (CEPT / Poland FM)
void rf_cb_am_uk(int on) { cb_uk = on; }	// EA7JRS: AM chosen in CB radio: the UK's 27/81 channels too
int rf_is_air(uint32_t hz) { return hz >= AIR_LO && hz < AIR_HI; }	// 1.3.1: the air band alone (AM only there)
// 1.8 (#202): CB in AM by the CB band setting applies to the VFO (and the scan / scope); a channel plays the mode it was
// programmed with (FM, or AM when it says so). A channel imported as FM on 27 MHz showed AM, and SK1 seemed to do nothing
static int cb_auto = 1;
void rf_cb_auto(int on) { cb_auto = on; }
int rf_is_am(uint32_t hz) { return (hz >= AIR_LO && hz < AIR_HI) || (cb_auto && !cb_fm && hz >= 26955000u && hz <= (cb_uk ? 27995000u : 27410000u)); }	// (26.955: Poland's channel 1)
void rf_tune(uint32_t hz, int wide, uint16_t ctcss_x10) { rf_tune_tone(hz, wide, ctcss_x10, 0); }

// 1.5 (Discord, Eric: fox hunting close in): Hunt's attenuator. The band's LNA stays off, so a strong transmitter a
// few metres away no longer fills the meter and its direction shows again; the FM receive paths only (the caller
// retunes), never DMR's
static int atten;
void rf_atten(int on) { atten = on != 0; }
int rf_atten_on(void) { return atten; }
// 1.7 (Discord: popping while scanning DMR; GitHub #168: dual watch played a DMR side B as FM): the scan and dual
// watch look at a digital channel on plain FM, for its carrier. The squelch still opens there, but the speaker stays
// off: it played the 4FSK as a pop or buzz until the channel's decoder took over. Every tune ends the look
static uint8_t peek_mute;
void rf_peek_mute(int on) { peek_mute = (uint8_t)(on != 0); if (peek_mute && open_now) speaker(0); }
void rf_tune_tone(uint32_t hz, int wide, uint16_t ctcss_x10, uint16_t dcs)
{
	int am = rf_is_am(hz) || want_am;
	peek_mute = 0;
	if (open_now) { speaker(0); open_now = 0; }
	pa_safe();
	pin_out(PIN_UHF_LNA, !atten && hz >= UHF_FROM);
	pin_out(PIN_VHF_LNA, !atten && hz < UHF_FROM);
	set_freq(hz);
	fd_wr(0x43, am ? 0x0048 : wide ? 0x3028 : (section == 'B' ? 0x3048 : 0x4008));
	if (am || want_ssb) rx_sub(0, 0); else rx_sub(ctcss_x10, dcs);	// 1.2.1: before the receiver is on
	state_rx();
	am_set(am && !want_ssb);
	ssb_set(want_ssb);
	if (want_ssb) am = 1;		// the squelch / level code takes it as AM below
	cur_hz = hz; cur_wide = wide; settle = 2; sq_over = 12;	// a new frequency: no tail carried over
	if (decode_route) c7_fm_rx(wide);
	rf.hz = hz; rf.am = (uint8_t)am; rf.open = 0; rf.carrier = 0;
}

void rf_mute(int m)
{
	forced_mute = m;
	if (m && open_now) { speaker(0); open_now = 0; rf.open = 0; }
}

static void am_step(uint16_t r67)	// keep a station's level near 0x67 = 142: overdriven AM distorts
{
	uint16_t raw = r67 & 0x1FF, avg = am_prev ? (uint16_t)((raw + am_prev) / 2) : raw;
	am_prev = raw;
	int db = ((int)avg - 142) / 2, old = am_i;
	if (db >= 10) {
		int want = am_gain[am_i].db - (db - 8);
		while (am_i > 0 && am_gain[am_i].db > want) am_i--;
		am_hold = 30;
	} else if (db >= 1) { if (am_i > 0) am_i--; am_hold = 30; }
	else if (db >= -6) am_hold = 30;
	else if (am_hold) am_hold--;
	else if (am_i < AM_TOP) am_i++;
	if (am_i != old) fd_wr(0x13, am_gain[am_i].w);
}

// 1.1.1: the FD6818B's 0x67 reads about 36 dB higher than the FD6818's for the same signal (an empty 146.52 read
// raw 168 = -76 dBm on a 01.050 radio, where section A reads about -112): taken off so the meter and squelch agree
#define RSSI_B_DB 36
// 1.1.3: the level this radio reads on a quiet channel, for each 10 MHz: the lowest FM reading taken with the
// squelch shut, rising 1 dB every 2 s while nothing lower comes (a passing noise source is forgotten). 0: none yet.
// The FD6818's dBm formula reads 20-40 dB high behind a radio's front end, by an amount that changes with the
// frequency and from radio to radio (RadioFoundry's hardware-dm1801pro.md 5.4), so one fixed number can't say where
// "empty" is: on some radios a fixed level threshold sat under the empty-channel reading
static int16_t quiet_db[131];
static uint8_t quiet_t;
static int quiet_slot(uint32_t hz) { uint32_t s = hz / 10000000u; return (int)(s > 130u ? 130u : s); }
int rf_quiet_dbm(void) { return quiet_db[quiet_slot(cur_hz)]; }
// Squelch levels: 0 always open; 1..9 open as the chip's noise reading falls under a threshold, 3 dB apart.
// Without a signal the reading is 43-63; a strong carrier reads about 8
void rf_poll(int sq)		// sq < 0: Monitor: open, whatever tone or code the channel listens for (1.3)
{
	int monitor = sq < 0;
	if (monitor) sq = 0;
	if (section == '-') return;
	if (settle) { settle--; return; }
	uint16_t r67 = fd_rd(0x67), r65 = fd_rd(0x65);
	int noise = r65 & 0xFF;
	int dbm = (int)((r67 & 0x1FF) >> 1) - 160 - (section == 'B' ? RSSI_B_DB : 0);
	if (cur_am || cur_ssb) { dbm -= am_gain[am_i].db; am_step(r67); }
	rf.rssi_raw = r67 & 0x1FF;
	rf.noise = (uint8_t)noise;
	rf.dbm = (int16_t)dbm;
	int qs = quiet_slot(cur_hz);
	if (!open_now && !cur_am && !cur_ssb && !forced_mute) {
		if (!quiet_db[qs] || dbm < quiet_db[qs]) { quiet_db[qs] = (int16_t)dbm; quiet_t = 0; }
		else if (++quiet_t >= 100) { quiet_t = 0; if (quiet_db[qs] < -40) quiet_db[qs]++; }
	}
	rf.quiet = quiet_db[qs];
	int tone_ok = 1, sub_c = -1;
	if (!cur_am && (cur_tone || cur_dcs)) {
		// 1.2.1: as the stock firmware's squelch state: found opens at once and counts for 300 ms after; the other
		// station's tail (found gone) shuts at once, so the end of a transmission makes no noise burst
		uint16_t c = fd_rd(0x0C);
		int found = SUB_FOUND(c) || (sub_seen & 1), tail = SUB_TAIL(c) || (sub_seen & 2);
		sub_seen = 0;
		if (found) sub_hold = SUB_HOLD;
		else if (tail) sub_hold = 0;
		else if (sub_hold) sub_hold--;
		tone_ok = sub_hold != 0;
		sub_c = (c & ~3) | (found ? 1 : 0) | (tail ? 2 : 0);
	}
	// 0.9.3: 4 units more open at every step (SQ 7 was so tight that tilting the radio closed it). OpenDMR's default
	// opens under 43; level 1 here is 43, level 9 is 19
	int thr = sq ? (cur_am ? 50 : 43) - 3 * (sq - 1) : 255;
	// opens at once; closes only after the noise has stayed over the threshold for a while (a fading or weak
	// station, NOAA weather at the edge, mustn't chop in and out), with a little more room once open
	int want = open_now ? noise < thr + 6 : noise < thr;
	// a strong signal keeps it open whatever the noise reading says: tilting the radio near a strong station (NOAA)
	// made multipath that read as noise and closed it for a second at a time, where the UV-32 kept playing.
	// The level goes up with the squelch setting: SQ 1 -106 dBm ... SQ 9 -90 dBm, all over the quiet-channel reading
	// of about -112 dBm (FM only; AM goes by its noise)
	// 1.1.1: only while the noise reading also says something is there (under the quiet-channel 43-63): on the
	// FD6818B (01.050 radios) the level read 36 dB high and held the squelch open on an empty channel
	// 1.1.2: that noise check on section B only; on A (classic radios) it chopped weak FM with "pshh" bursts
	// 1.1.3: the level only keeps an open squelch open, and counts from this radio's own quiet reading (SQ 1 8 dB over
	// it ... SQ 9 24 dB over). 1.1.2 let the level open A's squelch by itself: where the empty channel reads high, or
	// one reading jumped, it opened and the tail held it, so A hissed at every level up to 7 or 8. Opening is the
	// noise reading's job again, on both sections; holding still covers weak FM on A and multipath near a station
	if (sq && !cur_am && open_now && quiet_db[qs] && dbm >= quiet_db[qs] + 6 + 2 * sq) want = 1;
	if (cur_ssb) {			// SSB has no carrier: by the signal level, held 0.5 s through the pauses in speech
		want = !sq || dbm >= -118 + 3 * sq;
		if (want || !open_now) sq_over = 0; else if (++sq_over < 25) want = 1;
	}
	else if (want || !open_now) sq_over = 0;
	else if (++sq_over < 12) want = 1;			// 12 polls of 20 ms: about a quarter of a second of tail
	// 1.7 (GitHub #125, Discord: the squelch tail): the hold above is for a weak or fading station; a carrier that
	// was well over the empty channel's level and is now down at it, with the noise saying nothing is there, has
	// gone: the speaker shuts at once instead of playing a quarter of a second of noise. A weak station (never 12 dB
	// over) keeps the hold; Monitor (sq 0), AM and SSB are left as they were
	// (the peak falls 3 dB a poll, so a level that takes a few polls to sink still counts as the carrier that went)
	// 1.7 test2 (the owner's black radio kept the tail): a strong carrier (24 dB or more over the floor) whose level has
	// fallen 20 dB or more under its peak to within 16 dB of the floor, with the noise reading well into the empty
	// channel's, has gone too: there the level sank slowly after a close transmitter let go, so "at the floor" came only
	// as the quarter second ran out. A strong station's multipath (a noisy reading, its level still high) keeps it open
	int q0 = quiet_db[qs];
	if (sq && open_now && !cur_am && !cur_ssb && q0 && noise >= thr &&
	    ((sq_pk >= q0 + 12 && dbm <= q0 + 4) || (sq_pk >= q0 + 24 && dbm <= sq_pk - 20 && dbm <= q0 + 16 && noise >= thr + 6))) {
		want = 0; sq_over = 12; rf.ste_n++;
	}
	sq_pk = (int16_t)(open_now && dbm < sq_pk - 3 ? sq_pk - 3 : dbm);
	int open = want && (tone_ok || monitor) && !forced_mute;
	if (open != open_now) { open_now = open; speaker(open && !peek_mute); }
	rf.open = (uint8_t)open;
	rf.carrier = (uint8_t)(want != 0);
	if (sub_c >= 0) {			// for Tools > Radio check: what the chip says about the tone or code
		rf.sub = (uint16_t)sub_c;
		if (want && rf.sub_n < 9999) { rf.sub_n++; if (sub_c & 1) rf.sub_found++; if (sub_c & 2) rf.sub_tail++; }
	}
}

int rf_level(void)		// one quick signal reading at the current frequency (scope, scan): dBm
{
	if (section == '-') return -160;
	return (int)((fd_rd(0x67) & 0x1FF) >> 1) - 160 - (section == 'B' ? RSSI_B_DB : 0) - (cur_am ? am_gain[am_i].db : 0);
}

void rf_quick_tune(uint32_t hz)	// retune without touching the audio or the tone (scope sweeps)
{
	if (section == '-') return;
	pin_out(PIN_UHF_LNA, !atten && hz >= UHF_FROM);
	pin_out(PIN_VHF_LNA, !atten && hz < UHF_FROM);
	set_freq(hz);
	state_rx();
	cur_hz = hz;
}

uint16_t rf_reg(uint8_t r) { return fd_rd(r); }

// ---- transmit (FM) ----
static int txing, tx_dcs;
static uint32_t tx_since;		// 1.5 (PR #86): when this transmission began (millis), for the duty cycle
void radio_duty_add(uint32_t ms);
static uint16_t tx_drive, r24;
static uint32_t tx_hz;
int rf_transmitting(void) { return txing; }
void rf_vox_listen(int on)		// 1.1.3: see vox_route
{
	vox_route = on;
	if (!txing && !decode_route && !open_now) pin_out(PIN_AUDIO_SEL, !on);
	spk_last = -1;			// (the speaker switches set by hand: the next speaker() writes them all)
}
int rf_mic_level(void) { return txing && section != '-' ? (int)(fd_rd(0x64) & 0x7FFF) : -1; }	// 1.1.3: the FD6818's mic amplitude in FM TX
// Battery saver (1.1): the receiver chip naps (register 0x30 off, 0x37 into its sleep setting, as the stock firmware
// does it) and wakes with its own 0x37 value back; the caller retunes after waking
static uint16_t r37_awake; static int napping;
void rf_sleep(int on)
{
	if (section == '-' || txing || on == napping) return;
	// 1.1.2: section B naps with its own words (RadioFoundry, hardware-dm32.md 8.10): 0x9D00 in DMR, 0x9D17 in FM, and wakes
	// with 0x9D1F. A's 0x1D00 cleared B's bit 15, which its synthesizer needs to lock
	if (on) {
		r37_awake = fd_rd(0x37); speaker(0); open_now = 0; rf.open = 0; fd_wr(0x30, 0x0000);
		fd_wr(0x37, section == 'B' ? (dmr_mode ? 0x9D00 : 0x9D17) : 0x1D00); napping = 1;
	}
	else { fd_wr(0x37, section == 'B' ? 0x9D1F : (r37_awake ? r37_awake : 0x1D0F)); delay_ms(8); napping = 0; }
}
int rf_napping(void) { return napping; }
// 1.2.1: every few ms from the main loop: a "found" or "tail" flag that shows only briefly is kept for the next rf_poll
// 1.8: the Tone finder asks the chip's own DCS decoder (the one the squelch uses) which way up a code it has read is:
// 1 as named, -1 upside down, 0 not known yet. Only while the flat audio is on (rf_dmr turns the detector off)
void rf_dcs_probe(uint16_t code) { if (section == '-') return; if (code) sub_dcs(code & 0x1FF, 0x8000); else fd_wr(0x51, 0x0000); fd_wr(0x52, 0x028F); }
int rf_dcs_probe_read(void) { uint16_t c = section == '-' ? 0 : fd_rd(0x0C) & 0xC000; return c == 0x4000 ? 1 : c == 0x8000 ? -1 : 0; }
// 1.8 test7 (the owner's test6 sheet: 100.0 shown for 67.0 and for D023N): the chip's own sub-audio scan, as the UV-32
// firmware reads it on the same chip family (and the open UV-K5 firmware: GetCxCSSScanResult). 0x51 = 0x0300: no tone
// squelch, the scan free. 0x69 bit 15 clear: a DCS word found, its low 12 bits in 0x6A (100 + the 9-bit code);
// 0x68 bit 15 clear: a CTCSS tone, its low 13 bits Hz x 20.65. Not yet seen on a DM-32: the Tone screen shows both
// words, so a photo tells
void rf_sub_scan(int on) { if (section == '-') return; fd_wr(0x51, on ? 0x0300 : 0x0000); }
int rf_sub_scan_read(uint16_t *v)	// 1 CTCSS (*v in 0.1 Hz), 2 DCS (*v: the word's low 12 bits), 0 nothing
{
	if (section == '-' || txing || napping) return 0;
	uint16_t h = fd_rd(0x69);
	if (!(h & 0x8000)) { *v = fd_rd(0x6A) & 0xFFF; return 2; }
	h = fd_rd(0x68);
	if (!(h & 0x8000)) { *v = (uint16_t)((uint32_t)(h & 0x1FFF) * 4843u / 10000u); return 1; }
	return 0;
}
static uint8_t  nb_active;
static uint8_t  ism_active, ism_fsk, ism_wide;
void rf_sub_peek(void)
{
	if (section == '-' || txing || nb_active || ism_active || napping || dmr_mode || cur_am || !(cur_tone || cur_dcs) || cur_tone == 0xFFFF) return;
	uint16_t c = fd_rd(0x0C);
	if (SUB_FOUND(c)) sub_seen |= 1;
	if (SUB_TAIL(c)) sub_seen |= 2;
}

static void ramp(uint16_t from, uint16_t to, int steps, int us)
{
	for (int i = 1; i <= steps; i++) { DAC_B = (uint32_t)(from + ((int32_t)to - from) * i / steps); delay_us((uint32_t)us); }
}

// Key up on hz: tone 0 none, 1 CTCSS (value 0.1 Hz), 2 DCS, 3 DCS inverted (value octal code); power 0..2.
// Refuses (0) when the RF section didn't lock at start-up or hz is outside the PA's bands (136-174, 400-470 MHz)
// The installer finds "WXTXPOL" and sets the byte after it; volatile so the compiler reads it at run time.
static const volatile struct { char magic[8]; uint8_t mode; } txpol = { "WXTXPOL", 0 };
int tx_policy(void) { return txpol.mode <= 2 ? txpol.mode : 1; }	// anything unknown: listen only
// 1.25 m (222-225 MHz), experimental: the DM-32's power amplifier and its factory calibration are made for VHF and
// UHF (no 220 MHz table), so power there is the VHF path's, untested. Only in a build made with -DWAVEX_TX220.
#ifdef WAVEX_TX220
#define IN_220(hz) ((hz) >= 222000000u && (hz) <= 225000000u)
#else
#define IN_220(hz) 0
#endif
// 1.5 (PR #86, EA7JRS): transmit only where the radio's FCC grant and EU type examination say it does (136-174 and
// 400-470 MHz, 2AJGM-DM32UV / B2507035): the PA reaches 480 MHz, but 470-480 was never tested for it. (220 MHz only in
// a -DWAVEX_TX220 build, as before.) And never in 406.0-406.1 MHz, the Cospas-Sarsat distress beacons' band (ITU RR
// 5.266 / 5.267; the FCC grant lists 400-406 and 406.1-470 MHz)
int tx_hw_ok(uint32_t hz) { return (hz >= 136000000u && hz <= 174000000u) || (hz >= 400000000u && hz <= 470000000u && !(hz >= 406000000u && hz <= 406100000u)) || IN_220(hz); }
int tx_policy_ok(uint32_t hz, int digital)
{
	if (!tx_hw_ok(hz)) return 0;	// the hardware
	int m = tx_policy();
	if (m == 2) return 1;
	if (m == 1) return 0;
	if ((hz >= 144000000u && hz <= 148000000u) || (hz >= 420000000u && hz <= 450000000u) || IN_220(hz)) return 1;		// 2 m, 70 cm (and 1.25 m)
	if (digital) return 0;
	return (hz >= 462550000u && hz <= 462725000u) || (hz >= 467550000u && hz <= 467725000u);		// GMRS, FM only
}

// Why a transmission on hz is refused, in words (two lines): every refusal said "Out of TX band", so a CB channel
// (no transmitter there), a marine channel and a frequency outside this install's bands looked the same. In the
// order of the checks: the chip, 406 MHz, the hardware, the install, and else the synthesizer not locking
// Copyright (C) 2026 Manuel - EA7JRS, GPL-3.0-or-later
const char *rf_tx_why(uint32_t hz, int digital)
{
	if (section == '-') return "Radio chip not locked";
	if (hz >= 406000000u && hz <= 406100000u) return "406.0-406.1 MHz: distress\nbeacons, never transmitted";
	if (!tx_hw_ok(hz)) return hz < 136000000u ? "No transmitter below 136 MHz\nTX: 136-174, 400-470 MHz" : "No transmitter on this frequency\nTX: 136-174, 400-470 MHz";
	int m = tx_policy();
	if (m == 1) return "Listen-only install\n(chosen in the installer)";
	if (m == 0 && !tx_policy_ok(hz, digital)) {
		if (digital && tx_policy_ok(hz, 0)) return "GMRS: FM only\n(no digital modes)";
		if (hz >= 156000000u && hz <= 162025000u) return "Marine VHF: receive only\nTX: 2 m, 70 cm and GMRS (FM)";
		return "Not in this install's TX bands\nTX: 2 m, 70 cm and GMRS (FM)";
	}
	return "TX synthesizer did not lock\nTry again (Radio check counts it)";
}

int rf_tx_on(uint32_t hz, int wide, int power, int tone, uint16_t value)
{
	if (section == '-' || txing) return 0;
	if (!tx_policy_ok(hz, 0)) return 0;
	if (!tx_hw_ok(hz)) return 0;
	if (open_now) { speaker(0); open_now = 0; rf.open = 0; }
	tx_hz = hz;
	if (IN_220(hz) && power > 1) power = 1;	// 1.25 m: at most mid power until it has been measured
	tx_drive = cal_drive(hz, power);
	int uhf = hz >= UHF_FROM;
	c7_mod_bias(cal_tx_center(), cal_modcal(hz));
	pin_out(PIN_VHF_LNA, 0);
	pin_out(PIN_UHF_LNA, 0);
	set_freq(hz);
	// 1.2.1: the tone or code from the FD6818's generator, as the stock firmware: CTCSS 0x9000 | level; a code
	// 0x8000 | level and inverted 0xA000 | level on the classic chip, the other way round on the FD6818B (stock
	// 01.050's 0x300E58C; OpenDMR #375: with the classic words a 01.050 radio sent D455N as D455I)
	if (tone == 1) sub_ctcss(value);
	else if (tone >= 2) sub_dcs(value, ((tone == 3) != (section == 'B')) ? 0xA000 : 0x8000);
	else sub_none();
	tx_dcs = tone >= 2;
	if (section == 'B') fd_wr(0x28, 0x0A40);
	spk_last = -1;
	if (section == 'A') {			// analog TX preparation (section B's set-up has none)
		fd_wr(0x3F, 0x0000);
		fd_wr(0x40, 0x34EA);
		fd_wr(0x37, 0x1D0F);
	}
	r24 = fd_rd(0x24);			// the tone decoder's input: cleared for TX, back at RX
	fd_wr(0x24, 0x0000);
	if (cal_valid()) fd_wr(0x40, (uint16_t)((section == 'B' ? 0x3480 : 0x3400) + cal_reg40(hz)));
	c7_tx_tone(0, 0);			// 1.2.1: nothing from the HR_C7000 under it
	c7_fm_tx(wide);
	pin_out(PIN_AUDIO_SEL, 1);		// the mic to the analog FM path
	spk_last = -1;
	fd_wr(0x43, wide ? 0x3028 : (section == 'B' ? 0x3048 : 0x4008));
	fd_wr(0x52, 0x028F);			// 1.2.1: on both sections, as the stock firmware at every switch to TX (the tail off)
	if (section == 'B') { fd_wr(0x37, 0x9D1F); fd_wr(0x30, 0x0200); }
	fd_wr(0x30, 0xC1FE);			// TX on
	fd_wr(0x50, 0x3B18);			// TX audio on
	delay_ms(1);
	if (!locked(10)) {			// the synthesizer must lock on the TX frequency, or the PA stays off
		fd_wr(0x50, 0xBB18); c7_fm_idle(); fd_wr(0x30, 0x0000);
		fd_wr(0x24, r24);
		rf.pll_fail++;
		uint16_t t = cur_tone, d = cur_dcs; cur_tone = 0xFFFF;
		rf_tune_tone(cur_hz, cur_wide, t, d);
		return 0;
	}
	DAC_PD &= ~0x02u;			// DAC B powered
	pin_out(uhf ? PIN_UHF_PA : PIN_VHF_PA, 1);
	ramp(0, tx_drive, 25, 200);		// 5 ms up: no key-up splatter
	txing = 1; tx_since = millis();
	return 1;
}

// 1.2.1: the end of a DCS transmission: the 134.4 Hz turn-off code (0x52 bit 15, the stock firmware's 0x300E99C), so
// the other radio's squelch shuts before the carrier drops. 1: it is on; the caller keeps the carrier 180 ms
int rf_tx_tail(void)
{
	if (!txing || !tx_dcs) return 0;
	fd_wr(0x52, 0x828F);
	return 1;
}

void rf_tx_off(void)
{
	if (!txing) return;
	ramp(tx_drive, 0, 50, 200);		// 10 ms down
	delay_us(300);
	pa_safe();
	DAC_PD |= 0x02u;
	fd_wr(0x50, 0xBB18);			// TX audio muted
	c7_fm_idle();
	fd_wr(0x30, 0x0000);
	fd_wr(0x51, 0x0000);			// 1.2.1: the generator off; the receive set-up below writes its own word
	if (section == 'B') fd_wr(0x37, 0x9D1F); else fd_wr(0x37, 0x1F0F);
	fd_wr(0x24, r24);
	txing = 0; tx_dcs = 0;
	radio_duty_add(millis() - tx_since);
	uint16_t t = cur_tone, d = cur_dcs;
	cur_tone = 0xFFFF;			// force the receive tone set-up again
	rf_tune_tone(cur_hz, cur_wide, t, d);
	if (!decode_route) pin_out(PIN_AUDIO_SEL, !vox_route);	// 1.1.3: the mic's receive route again (TX left it on the FM path)
	spk_last = -1;			// (the speaker switches set by hand: the next speaker() writes them all)
}

uint16_t rf_tx_drive(void) { return tx_drive; }

// ---- DMR: the FD6818's DMR set-up, and per-burst keying from the modem's interrupts ----
static const rv_t a_dmr[] = {
	{0x47,0x0000},{0x30,0x0000},{0x30,0x0000},{0x13,0x037E},{0x47,0x0140},{0x48,0xBBBF},{0x7E,0xB03F},{0x2B,0x0700},
	{0x43,0x4048},{0x78,0x6968},{0x30,0x0000},{0x32,0x0244},{0x37,0x1F1F},{0x30,0x0000},{0x30,0xBFF1},{0x47,0x0140},
	{0x3F,0x0000},{0x47,0x0140},
};
static const rv_t b_dmr[] = { {0x47,0x6943},{0x48,0xB2FD},{0x7E,0xB03F},{0x2B,0x0700},{0x28,0x0A40},{0x3F,0x0000} };
// 1.3 test6: the newer RF section's DMR receive as the stock firmware has it. Read from DM32.NRFB.01.050 itself:
// its mode set-up writes the words above (47 = 6943 among them), and its "back to receive" routine (the one in RAM
// that every receive entry and every burst end goes through) then writes 47 = 0140 on a digital channel: the chip's
// normal audio output, whose three filters 2B = 0700 has switched off, at the level 48 = B2FD sets. So the stock
// firmware never receives DMR through 6943 (the output that bypasses everything, with its inversion bit set); its
// modem set-up is the classic radios' word for word, receive inversion (RF_MODE bit 15) included.
// RadioFoundry and OpenDMR receive through 6943 with that inversion off, and so did WaveX up to test5: there the
// green radios decoded a call once they had it but took it late or not at all, worst from a sender a little off
// their own frequency (one of the owner's two never heard the classic radio beside it).
// The set-ups (rf_dmr_b_set): the audio output (1 the stock firmware's, 0 the bypassing one) and the chip's own
// frequency control (0x73 bit 4 = off; on in the power-on set and in the stock firmware; OpenDMR turns it off, its
// loop hunts on a sender that comes and goes). dmr.c picks one and tells the modem which way up the audio comes
// (rf_dmr_b_af). The modes demodulated here (P25, NXDN, YSF, M17, D-STAR ...) keep the bypassing output as before
#define B_AFC_ON	0x6681
#define B_AFC_OFF	0x6691
static uint8_t b_af;		// 1: the stock firmware's audio output is on (section B, DMR)
static uint32_t dmr_rx_hz, dmr_tx_hz;
static uint16_t dmr_drive;

void rf_dmr(int on, uint32_t rx_hz)	// DMR receive on rx_hz (on), or back to FM (the caller retunes)
{
	peek_mute = 0;
	if (open_now) { speaker(0); open_now = 0; rf.open = 0; }
	pa_safe();
	if (on) {
		fd_wr(0x51, 0x0000);		// no FM receive tone: it would ride on the 4FSK
		// 1.1.2: section B as OpenDMR / RadioFoundry checked it on these radios: the no-tone words, the AFC off
		// 1.1.2b: section B as RadioFoundry's DM-32 B variant, word for word (the 0x2E / 0x2F / AFC words are gone)
		// 1.1.2c: and the no-tone sub-audio words, as RadioFoundry's set_mode(DMR) writes them (css_words(false)); test6
		// left them out, so after a DCS channel B entered DMR with the DCS pair
		if (section == 'B') { fd_table(b_dmr, N(b_dmr)); fd_wr(0x2E, 0x8608); fd_wr(0x2F, 0x1890); }
		else fd_table(a_dmr, N(a_dmr));
		b_af = 0;
		pin_out(PIN_UHF_LNA, rx_hz >= UHF_FROM);
		pin_out(PIN_VHF_LNA, rx_hz < UHF_FROM);
		set_freq(rx_hz);
		// the DMR filter word: 0x4048 on A, 0x3048 on B (B's 0x4048 left the receiver nearly deaf: S0 a foot away)
		fd_wr(0x43, section == 'B' ? 0x3048 : 0x4048);
		state_rx();
		pin_out(PIN_SPK_SRC, 0);	// the FD6818's audio into the HR_C7000 (DMR receive needs it)
		spk_last = -1;
		pin_out(PIN_AUDIO_SEL, 0);	// the mic to the DMR codec
		spk_last = -1;
		dmr_rx_hz = rx_hz;
		cur_tone = 0xFFFF; cur_dcs = 0;
	} else if (dmr_mode) {
		if (section == 'B') { fd_wr(0x73, B_AFC_ON); fd_table(b_fm, N(b_fm)); } else fd_table(a_fm, N(a_fm));	// FM as before
		if (fm_rx_db) fm_af();				// 1.5: Settings > FM > RX gain
		cur_tone = 0xFFFF; b_af = 0;
	}
	dmr_mode = on;
	rf.section = section;
}

// 1.1.2: section B's full receive sequence (0x37, idle, 0x0200, receive) at the start and end of each DMR transmission,
// as RadioFoundry sets the state at every key-up; the bursts in between switch straight. Without it B went deaf to
// DMR after transmitting, and after a long over stopped transmitting until restarted
void rf_dmr_b_reset(void)
{
	if (section != 'B' || !dmr_mode) return;
	if (dmr_tx_hz && dmr_tx_hz != dmr_rx_hz) set_freq(dmr_rx_hz);
	fd_wr(0x30, 0x0000); state_rx();
	pin_set(dmr_rx_hz >= UHF_FROM ? PIN_UHF_LNA : PIN_VHF_LNA, 1);
}
void rf_dmr_tx_setup(uint32_t tx_hz, int power) { if (IN_220(tx_hz) && power > 1) power = 1; dmr_tx_hz = tx_hz; dmr_drive = cal_drive(tx_hz, power); rf_dmr_b_reset(); }

// Section B's DMR receive set-up (the comment at b_dmr): through idle, the words, back to receive, and only then the
// audio output's word, in the stock firmware's order. Not while transmitting; nothing on the classic section
void rf_dmr_b_set(int af_stock, int afc_on)
{
	if (section != 'B' || !dmr_mode || txing) return;
	fd_wr(0x30, 0x0000);
	fd_wr(0x73, afc_on ? B_AFC_ON : B_AFC_OFF);
	fd_wr(0x47, 0x6943);
	state_rx();
	b_af = (uint8_t)(af_stock != 0);
	if (b_af) fd_wr(0x47, 0x0140);
	fd_wr(0x3F, 0x0000);
}
// 1: the audio reaches the modem the way the classic section's does (RF_MODE bit 15 set); 0: section B's bypassing
// output, the other way up (bit 15 clear)
int rf_dmr_b_af(void) { return section != 'B' || b_af; }
// The signal level now, for dmr.c's watch for a signal nothing is decoded from (the squelch isn't polled in DMR)
int rf_dmr_level(void) { return dmr_mode && !txing ? rf_level() : -160; }
// From the modem's RF TX interrupt (a burst starts ~2.6 ms later) and back after it. Interrupt context
int rf_dmr_key(int on)
{
	int uhf = dmr_tx_hz >= UHF_FROM;
	if (on) {
		pin_out(PIN_VHF_LNA, 0); pin_out(PIN_UHF_LNA, 0);
		// 1.1.2 test20: section A's TX words as the stock 01.049 writes them at each switch to TX (0x37 = 0x1D0F, 0x52 =
		// 0x028F, then idle and TX); WaveX left 0x37 at its DMR receive 0x1F1F and never wrote 0x52 on A
		// 1.1.2 test27: section A in DMR as the stock 01.049 sends each burst (0x2b674, OpenDMR's dmr_burst_tx): the
		// frequency written again (the synthesizer then locks in ~1.3 ms; after a bare idle step it hadn't locked
		// within the 3 ms the old lock wait allowed), idle, the AF output off, 0x37 / 0x52, idle, TX
		if (section == 'A' && dmr_mode) {
			set_freq(dmr_tx_hz);
			fd_wr(0x47, (uint16_t)(fd_rd(0x47) & ~0x0F00));
			fd_wr(0x37, 0x1D0F); fd_wr(0x52, 0x028F);
		}
		if (dmr_tx_hz != dmr_rx_hz) { if (!(section == 'A' && dmr_mode)) set_freq(dmr_tx_hz); }
		else if (section != 'B') fd_wr(0x30, 0x0000);
		if (section == 'B') { fd_wr(0x52, 0x028F); fd_wr(0x30, 0xC1FE); } else fd_wr(0x30, 0xC1FE);	// B: no idle step
		fd_wr(0x50, 0x3B18);
		// the synthesizer needs a moment after switching to TX (reading it at once failed now and then, and in the
		// continuous modes one failed read left the whole transmission without the PA): up to 3 ms for the lock
		int ok = 0;
		// 1.1.2 test18: not on section B, which never shows the bit here: its 3 ms wait put the PA on 0.45 ms before
		// the burst's first symbol, less than the PA's rise (0.9 ms on UHF, RadioFoundry's key-up), so every burst
		// started dark. B is keyed at once, 3.45 ms ahead, as RadioFoundry keys it on timing alone
		// 1.1.2 test20: and not on section A either: A's idle step makes it lock again at every burst, the wait put
		// the PA on late or (past 3 ms) not at all, so A's DMR never went out. RadioFoundry keys both sections on the
		// burst's timing alone (burst_on), the lock proven at start-up
		ok = 1;
		for (int t = 0; t < 60 && !ok; t++) { if (fd_rd(0x0C) & 0x0200) ok = 1; else delay_us(50); }
		// 1.1.2b: section B (01.050 radios) doesn't show the lock bit within a burst's lead time, so every burst was
		// refused and only the synthesizer's leak got out (heard a foot away, no PA buzz). RadioFoundry keys B's PA
		// on its timing alone, the lock having been proven at start-up; the miss is still counted for Radio check
		if (!ok) { rf.pll_fail++; if (section != 'B') return 0; }	// A: not locked, no PA (the caller may try again)
		DAC_PD &= ~0x02u;
		pin_set(uhf ? PIN_UHF_PA : PIN_VHF_PA, 1);
		DAC_B = dmr_drive;
		rf.pa_keys++;
		return 1;
	} else {
		DAC_B = 0;
		pin_set(PIN_UHF_PA, 0); pin_set(PIN_VHF_PA, 0);
		fd_wr(0x50, 0xBB18);
		if (section == 'A' && dmr_mode) {	// A: stock 01.049's burst end (0x2b6a0, OpenDMR's dmr_burst_rx)
			set_freq(dmr_rx_hz);
			fd_wr(0x32, 0x0244); fd_wr(0x37, 0x1F1F);
			fd_wr(0x30, 0x0000); fd_wr(0x30, 0xBFF1);
			fd_wr(0x47, 0x0140); fd_wr(0x3F, 0x0000);	// the AF output back to the HR_C7000
		}
		else if (dmr_tx_hz != dmr_rx_hz) { set_freq(dmr_rx_hz); state_rx(); }
		else if (section == 'B') fd_wr(0x30, 0xBFF1);		// B: straight back to receive
		else { fd_wr(0x30, 0x0000); fd_wr(0x30, 0xBFF1); }
		pin_set(dmr_rx_hz >= UHF_FROM ? PIN_UHF_LNA : PIN_VHF_LNA, 1);
	}
	return 0;
}

// ---- Freq counter (1.1, experimental): the chip's frequency-scan counter, as the BK4819 family does it ----
static uint16_t fc_saved32; static int fc_on;
void rf_counter(int on)
{
	if (on && !fc_on) { fc_saved32 = fd_rd(0x32); fd_wr(0x32, 0x0245); fc_on = 1; }
	else if (!on && fc_on) { fd_wr(0x32, fc_saved32); fc_on = 0; }
}
int rf_counter_read(uint32_t *r0d, uint32_t *r0e)	// >0: the frequency in 10 Hz units; 0: still counting
{
	if (!fc_on) return 0;
	uint16_t hi = fd_rd(0x0D), lo = fd_rd(0x0E);
	*r0d = hi; *r0e = lo;
	if (hi & 0x8000) return 0;
	uint32_t v = ((uint32_t)(hi & 0x7FF) << 16) | lo;
	fd_wr(0x32, 0x0244); fd_wr(0x32, 0x0245);	// start the next count
	return v >= 1600000 && v <= 130000000 ? (int)v : 0;
}

// ---- Narrowband 400-406 MHz Radiosonde RX on FD6818 ----
static uint16_t nb_saved_43, nb_saved_47, nb_saved_48, nb_saved_2b, nb_saved_7e, nb_saved_4a, nb_saved_3f, nb_saved_13;
static uint16_t nb_saved_51, nb_saved_28, nb_saved_2e, nb_saved_2f, nb_saved_73, nb_saved_37;
static uint8_t  nb_saved_am;
void rf_ism_stop(void);

void rf_nb_rx(uint32_t hz, int is_fsk, int wide_25k)
{
	if (section == '-' || !hz) return;
	if (ism_active) rf_ism_stop();
	if (napping) rf_sleep(0);
	pa_safe();
	if (open_now) { speaker(0); open_now = 0; rf.open = 0; }
	if (!nb_active) {
		nb_saved_51 = fd_rd(0x51);
		nb_saved_43 = fd_rd(0x43);
		nb_saved_47 = fd_rd(0x47);
		nb_saved_48 = fd_rd(0x48);
		nb_saved_2b = fd_rd(0x2B);
		nb_saved_7e = fd_rd(0x7E);
		nb_saved_4a = fd_rd(0x4A);
		nb_saved_3f = fd_rd(0x3F);
		nb_saved_13 = fd_rd(0x13);
		if (section == 'B') {
			nb_saved_28 = fd_rd(0x28);
			nb_saved_2e = fd_rd(0x2E);
			nb_saved_2f = fd_rd(0x2F);
			nb_saved_73 = fd_rd(0x73);
		}
		if (section == 'A') nb_saved_37 = fd_rd(0x37);
		nb_saved_am = rf.am;
	}
	pin_out(PIN_UHF_LNA, !atten && hz >= UHF_FROM);
	pin_out(PIN_VHF_LNA, !atten && hz < UHF_FROM);
	set_freq(hz);
	fd_wr(0x51, 0x0000);
	fd_wr(0x43, wide_25k ? 0x3028 : (section == 'B' ? 0x3048 : 0x4048));
	fd_wr(0x2B, 0x0700);
	fd_wr(0x7E, 0xB03F);
	fd_wr(0x3F, 0x0000);
	if (section == 'B') {
		fd_wr(0x28, 0x0A40);
		fd_wr(0x2E, 0x8608);
		fd_wr(0x2F, 0x1890);
		fd_wr(0x73, B_AFC_OFF);
	}
	if (!is_fsk) {
		fd_wr(0x47, 0x6740);
		fd_wr(0x13, 0x03FF);
		fd_wr(0x4A, 0x5450);
	} else if (section == 'B') {
		fd_wr(0x13, 0x03DF);
		fd_wr(0x4A, nb_saved_4a);
		fd_wr(0x47, 0x6943);
		fd_wr(0x48, 0xB2FD);
	} else {
		fd_wr(0x13, 0x037E);
		fd_wr(0x4A, nb_saved_4a);
		fd_wr(0x47, 0x0140);
		fd_wr(0x48, 0xBBBF);
	}
	if (section == 'A') fd_wr(0x37, 0x1F0F);
	state_rx();
	pin_out(PIN_SPK_SRC, 0);
	pin_out(PIN_AUDIO_SEL, 0);
	nb_active = 1;
	cur_hz = hz;
	cur_tone = 0xFFFF; cur_dcs = 0;
	rf.hz = hz;
	rf.am = (uint8_t)(!is_fsk);
}

void rf_nb_stop(void)
{
	if (!nb_active) return;
	fd_wr(0x51, nb_saved_51);
	fd_wr(0x43, nb_saved_43);
	fd_wr(0x47, nb_saved_47);
	fd_wr(0x48, nb_saved_48);
	fd_wr(0x2B, nb_saved_2b);
	fd_wr(0x7E, nb_saved_7e);
	fd_wr(0x4A, nb_saved_4a);
	fd_wr(0x3F, nb_saved_3f);
	fd_wr(0x13, nb_saved_13);
	if (section == 'B') {
		fd_wr(0x28, nb_saved_28);
		fd_wr(0x2E, nb_saved_2e);
		fd_wr(0x2F, nb_saved_2f);
		fd_wr(0x73, nb_saved_73);
	}
	if (section == 'A') fd_wr(0x37, nb_saved_37);
	if (fm_rx_db) fm_af();
	rf.am = nb_saved_am;
	nb_active = 0;
	cur_tone = 0xFFFF;
}

uint16_t rf_nb_rssi_raw(void)
{
	if (section == '-') return 0;
	return fd_rd(0x67) & 0x1FFu;
}

int rf_nb_rssi_dbm(void)
{
	if (section == '-') return -160;
	return (int)(rf_nb_rssi_raw() >> 1) - 160 - (section == 'B' ? RSSI_B_DB : 0);
}

// ---- Narrowband 433.92 MHz ISM RX on FD6818 ----
static uint32_t ism_rx_hz;
static uint16_t ism_saved_43, ism_saved_47, ism_saved_48, ism_saved_2b, ism_saved_7e, ism_saved_4a, ism_saved_3f, ism_saved_13;
static uint16_t ism_saved_51, ism_saved_28, ism_saved_2e, ism_saved_2f, ism_saved_73, ism_saved_37;
static uint8_t  ism_saved_am;

void rf_ism_rx(uint32_t hz, int is_fsk, int wide_25k)
{
	if (section == '-' || !hz) return;
	if (nb_active) rf_nb_stop();
	if (napping) rf_sleep(0);
	pa_safe();
	if (open_now) { speaker(0); open_now = 0; rf.open = 0; }
	if (!ism_active) {
		ism_saved_51 = fd_rd(0x51);
		ism_saved_43 = fd_rd(0x43);
		ism_saved_47 = fd_rd(0x47);
		ism_saved_48 = fd_rd(0x48);
		ism_saved_2b = fd_rd(0x2B);
		ism_saved_7e = fd_rd(0x7E);
		ism_saved_4a = fd_rd(0x4A);
		ism_saved_3f = fd_rd(0x3F);
		ism_saved_13 = fd_rd(0x13);
		if (section == 'B') {
			ism_saved_28 = fd_rd(0x28);
			ism_saved_2e = fd_rd(0x2E);
			ism_saved_2f = fd_rd(0x2F);
			ism_saved_73 = fd_rd(0x73);
		}
		if (section == 'A') ism_saved_37 = fd_rd(0x37);
		ism_saved_am = rf.am;
	}
	pin_out(PIN_UHF_LNA, !atten && hz >= UHF_FROM);
	pin_out(PIN_VHF_LNA, !atten && hz < UHF_FROM);
	set_freq(hz);
	fd_wr(0x51, 0x0000);
	// 25 kHz-class IF filter: on Section A (0x4819), 0x3628 keeps weak-signal BW at 3.0 kHz x2 (no bit 14);
	// on Section B (FD6818B, 0x4829), MUST keep 0x3028 (setting bit 14 causes deafness, see rf_dmr()).
	fd_wr(0x43, wide_25k ? (section == 'B' ? 0x3028 : 0x3628) : (section == 'B' ? 0x3048 : 0x4048));
	fd_wr(0x2B, 0x0700);	// bypass 300 Hz HPF, 3 kHz LPF, and de-emphasis for flat OOK/FSK envelope
	fd_wr(0x3F, 0x0000);
	if (section == 'B') {
		// 0x0B40 opens Section B's receive audio gate (needed for 0x47=0x6740 AM into HR_C7000;
		// PIN_AMP=0 and PIN_SPK_SRC=0 keep the loudspeaker silent). 0x0A40 is only for 0x6943 bypass.
		fd_wr(0x28, !is_fsk ? 0x0B40 : 0x0A40);
		fd_wr(0x2E, 0x8608);
		fd_wr(0x2F, 0x1890);
		fd_wr(0x73, B_AFC_OFF);
	}
	if (!is_fsk) {
		// Auto AGC ON (0x302E, matching a_fm/b_fm/Scope) so nearby 433 MHz signals do not clip the IF ADC
		// or AM demodulator and 0x67 RSSI stays calibrated across the full dynamic range.
		fd_wr(0x7E, 0x302E);
		fd_wr(0x13, section == 'B' ? 0x03DF : 0x037E);
		fd_wr(0x4A, 0x5450);
	} else if (section == 'B') {
		fd_wr(0x7E, 0xB03F);
		fd_wr(0x13, 0x03DF);
		fd_wr(0x4A, ism_saved_4a);
	} else {
		fd_wr(0x7E, 0xB03F);
		fd_wr(0x13, 0x037E);
		fd_wr(0x4A, ism_saved_4a);
	}
	if (section == 'A') fd_wr(0x37, 0x1F0F);
	state_rx();
	if (!is_fsk) {
		fd_wr(0x47, 0x6740);	// AM envelope demodulator to AF_OUT
		fd_wr(0x48, section == 'B' ? 0xB386 : 0xBBBF);
	} else if (section == 'B') {
		fd_wr(0x47, 0x6943);
		fd_wr(0x48, 0xB2FD);
	} else {
		fd_wr(0x47, 0x0140);
		fd_wr(0x48, 0xBBBF);
	}
	pin_out(PIN_SPK_SRC, 0);	// FD6818 AF_OUT -> HR_C7000 RX ADC (loudspeaker AMP stays OFF)
	pin_out(PIN_AUDIO_SEL, 0);
	ism_active = 1;
	ism_fsk = (uint8_t)(is_fsk != 0);
	ism_wide = (uint8_t)(wide_25k != 0);
	ism_rx_hz = hz;
	cur_hz = hz;
	cur_tone = 0xFFFF; cur_dcs = 0;
	rf.hz = hz;
	rf.am = (uint8_t)(!is_fsk);
}

void rf_ism_stop(void)
{
	if (!ism_active) return;
	fd_wr(0x51, ism_saved_51);
	fd_wr(0x43, ism_saved_43);
	fd_wr(0x47, ism_saved_47);
	fd_wr(0x48, ism_saved_48);
	fd_wr(0x2B, ism_saved_2b);
	fd_wr(0x7E, ism_saved_7e);
	fd_wr(0x4A, ism_saved_4a);
	fd_wr(0x3F, ism_saved_3f);
	fd_wr(0x13, ism_saved_13);
	if (section == 'B') {
		fd_wr(0x28, ism_saved_28);
		fd_wr(0x2E, ism_saved_2e);
		fd_wr(0x2F, ism_saved_2f);
		fd_wr(0x73, ism_saved_73);
	}
	if (section == 'A') fd_wr(0x37, ism_saved_37);
	if (fm_rx_db) fm_af();
	rf.am = ism_saved_am;
	ism_active = 0;
	cur_tone = 0xFFFF;
}

uint16_t rf_ism_rssi_raw(void)
{
	if (section == '-') return 0;
	return fd_rd_fast(0x67) & 0x1FFu;
}

int rf_ism_raw_to_dbm(uint16_t raw)
{
	if (section == '-') return -160;
	return (int)((raw & 0x1FFu) >> 1) - 160 - (section == 'B' ? RSSI_B_DB : 0);
}

uint16_t rf_ism_dbm_to_raw(int dbm)
{
	int v = (dbm + 160 + (section == 'B' ? RSSI_B_DB : 0)) * 2;
	if (v < 0) v = 0;
	if (v > 511) v = 511;
	return (uint16_t)v;
}

int rf_ism_rssi_dbm(void)
{
	if (section == '-') return -160;
	return rf_ism_raw_to_dbm(rf_ism_rssi_raw());
}
