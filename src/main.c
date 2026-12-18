// SPDX-License-Identifier: GPL-3.0-or-later
// WaveX for the Baofeng DM-32: the board, the screen, the keys, GPS and battery, and the WaveX screens.
#include <stdint.h>
#include "mini.h"
#include "hw.h"
#include "board.h"
#include "gfx.h"
#include "gps.h"
#include "rf.h"
#include "radio.h"
#include "led.h"
#include "port.h"
#include "version.h"
#include "cal.h"
#include "c7000.h"
#include "settings.h"
#include "codec.h"
#include "ui.h"
#include "track.h"
#include "boot.h"
#include "ism/ism433.h"

extern uint32_t __data_start, __data_end, __data_load, __bss_start, __bss_end, __noinit_end;
int main(void);

void reset_c(void)
{
	uint32_t *s = &__data_load, *d = &__data_start;
	while (d < &__data_end) *d++ = *s++;
	for (d = &__bss_start; d < &__bss_end; ) *d++ = 0;
	// 1.3: the spare RAM between the data (and the crash log after it) and the stack is painted, so Radio check can say how much of it the stack
	// has never touched (board_stack_free)
	{ volatile uint32_t here = 0; uint32_t stop = (uint32_t)&here - 128; for (d = &__noinit_end; (uint32_t)d < stop; ) *d++ = 0xA5A5A5A5u; (void)here; }
	main();
	for (;;) {}
}
uint32_t board_stack_free(void)		// bytes of RAM the stack has not reached since power-on
{
	extern uint32_t __stack_top;
	const uint32_t *q = &__noinit_end; uint32_t n = 0;	// (the crash log sits between the data and this)
	while (q < &__stack_top && *q == 0xA5A5A5A5u) { q++; n += 4; }
	return n;
}

// EA7JRS (Copyright (C) 2026 Manuel - EA7JRS): the stack's high-water mark, every 5 s. The painted RAM it has never
// reached (board_stack_free) is under STACK_WARN: the least ever is kept in the crash log (over a restart, so one that
// overflows into a crash is still told) and said once, for Tools > Radio check. RAM is short: a warning before a fault
static void stack_watch(void)
{
	static uint8_t told;
	if (crash_log.magic != CRASH_MAGIC) { crash_log.magic = CRASH_MAGIC; crash_log.count = 0; crash_log.quick = 0; crash_log.wd_quick = 0; crash_log.stack_low = 0xFFFF; }
	if (crash_log.stack_low > 8192u && crash_log.stack_low != 0xFFFF) crash_log.stack_low = 0xFFFF;	// (a log from before this field)
	uint32_t f = board_stack_free();
	if (f >= STACK_WARN || f >= crash_log.stack_low) return;
	crash_log.stack_low = (uint16_t)f;
	if (!told) { told = 1; ui_toast("Stack nearly full: Tools > Radio check"); }
}
static void read_battery(void)
{
	int mv = battery_mv();
	{ extern int ui_batt_trim_mv(void); if (mv > 1000) mv += ui_batt_trim_mv(); }	// Settings > Lock & power > Battery trim
	rv.battery_raw = (int16_t)battery_raw; rv.battery_ok = (uint8_t)battery_flag;
	if (mv < 4000 || mv > 10000) return;		// not a plausible 2-cell pack: keep the last value
	rv.battery_mv = (uint16_t)mv;
	int pct = (mv - 6600) * 100 / (8300 - 6600);	// 6.6 V empty .. 8.3 V full
	rv.battery = (uint8_t)(pct < 0 ? 0 : pct > 100 ? 100 : pct);
}

int main(void)
{
	board_init();
	dbg_puts("\nWaveX DM-32 " WAVEX_VERSION "\n");
#ifdef WAVEX_RTC_PROBE
	board_rtc_probe();
#endif
	disp_init();
	int own_pic = boot_screen();	// your own picture, if the PC page put one in
	if (!own_pic) boot_logo();	// else the WaveX one
	settings_load();	// the saved settings (data flash): before ui_init, which applies them
	ui_init();
	// 1.7 (Eric, PR #157): the time kept by the radio's battery-backed clock (RTC), so the clock is right before the GPS
	// gives one (or with the GPS off); the GPS takes over when it has the time
	uint8_t rtc[7];
	if (board_rtc_read(rtc) && ui_seed_rtc_local(rtc)) dbg_puts("RTC restore: local time loaded\n");
	else dbg_puts("RTC restore: no valid time\n");
	cal_load();		// the factory calibration: TX center, PA drive, deviation
	c7_init(cal_tx_center());
	codec_start();		// the voice codec from the slot to RAM (if the installer put one there)
	rf_init();		// the receiver: which RF section, then idle
	boot_jingle(ui_boot_sound(), !own_pic);	// the WaveX notes (Settings > Start-up sound), the waves over our picture
	radio_init();		// the codeplug's channels, the receiver on the first channel
	port_init();		// the cable: PC link, hotspot or KISS
	read_battery();
	gps_power(ui_gps_on());
	ui_redraw();
	backlight(1);
	// 1.1: a restart after a crash says so; the watchdog (Settings > Watchdog) unless SK2 is held at power-on
	if (crash_log.magic == CRASH_MAGIC && crash_log.fresh) { crash_log.fresh = 0; ui_toast("Restarted after a crash: Tools > Radio check"); }
	{ const char *n = radio_boot_note(); if (n) ui_toast(n); }
#ifdef WAVEX_NORPT
	{ int n = radio_boot_clean();	// a personal build kept clean: its one-time clean-up ran (radio.c)
	  if (n >= 0) {
		static char t[64] = "Repeaters and offsets removed\n";
		char *q = t + 30, d[6]; int k = 0;
		do { d[k++] = (char)('0' + n % 10); n /= 10; } while (n && k < 5);
		while (k) *q++ = d[--k];
		for (const char *w = " channels taken out"; *w;) *q++ = *w++;
		*q = 0;
		ui_clean_start(); ui_redraw(); ui_toast(t);
	  } }
#endif
	if (ui_watchdog_on() && keys_scan() != K_SK2) wd_start();
	uint32_t up_ms = 0;

	int held = K_NONE, count = 0, lit = 1, off_scans = 0;
	uint32_t last = millis(), held_ms = 0, idle_ms = 0, batt_ms = 0;
	for (;;) {
		gps_poll();
		port_poll();
		// the channel knob, read on every pass (not by interrupt): one step for each change of B, the way by A
		{
			static int enc_b = -1;
			int eb = pin_get(PIN_ENC_B) ? 1 : 0, ea = pin_get(PIN_ENC_A) ? 1 : 0;
			if (enc_b < 0) enc_b = eb;
			else if (eb != enc_b) {
				enc_b = eb;
				if (!lit) { lit = 1; backlight(1); }
				else ui_knob(ea == eb ? -1 : 1);
				idle_ms = 0;
			}
		}
		uint32_t now = millis(), dt = now - last;
		{ static uint32_t pk; if (now - pk >= 3) { pk = now; rf_sub_peek(); } }	// 1.2.1: tone / code flags, every 3 ms
		if (dt < 10) continue;
		last = now;
		wd_feed();
		if (up_ms < 10000 && (up_ms += dt) >= 10000) wd_up_10s();
		gps_tick(dt);
		radio_tick(dt);
		ui_tick(dt);
		batt_ms += dt;
		if (batt_ms >= 5000) { batt_ms = 0; read_battery(); stack_watch(); }
		off_scans = pin_get(PIN_PWR_SENSE) ? off_scans + 1 : 0;
		if (off_scans > 30) { if (rf_transmitting()) { ism433_tx_abort(); radio_ptt(0); } track_flush(); settings_flush(); power_off(); }	// knob off 0.3 s
		settings_tick(dt);
		int k = keys_scan();
		ui_key_raw(k);
		// PTT: its own pin, read every scan, two scans to change (it shares the cable's RX line)
		static int ptt_now, ptt_n;
		int p = !pin_get(PIN_PTT) && !port_ptt_masked();	// the PC talking on the line is not PTT
		if (p != ptt_now) { if (++ptt_n >= 2) { ptt_now = p; ptt_n = 0; if (!lit && p) { lit = 1; backlight(1); } ui_ptt(p); } }
		else ptt_n = 0;
		if (k == K_PTT) k = K_NONE;
		// backlight: off after the Settings time with no key; the first key only wakes it
		uint32_t limit = ui_backlight_ms();
		static uint32_t apo_ms;			// Auto power off: no key, no PTT, nothing heard for this long
		{ extern int ui_wake_on_signal(void); if (!lit && rv.rx && ui_wake_on_signal()) { lit = 1; backlight(1); idle_ms = 0; } }	// Dim, wake on signal
		{ extern int ui_pc_active(void); if (ui_pc_active()) { idle_ms = 0; if (!lit) { lit = 1; backlight(1); } } }	// 1.3.1: the PC at work: the screen lit
		{ extern int ui_page_wake(void); if (ui_page_wake()) { if (!lit) { lit = 1; backlight(1); } idle_ms = 0; } }	// a new page: screen on
		if (k == K_NONE && !ptt_now) { idle_ms += dt; if (lit && limit && idle_ms > limit) { lit = 0; backlight(0); } }
		else idle_ms = 0;
		{	// 1.2: the top LED as on the stock firmware: green while receiving, red while transmitting; and with "RX/TX + blink"
			// a short green blink every 5 s while the screen is dim, so you can see the radio is on (GitHub #24). With "All"
			// (led.h) also emergencies, a muted signal, something unread, a scan and a low battery
			extern int ui_led_mode(void); extern int ui_led_flags(void);
			static int g_on, r_on;
			int f = ui_led_flags(), g, r;
			uint8_t tx_led = (uint8_t)(rv.tx || rf_transmitting());
			led_in_t in = { (uint8_t)ui_led_mode(), tx_led, rv.rx, rv.blocked, (uint8_t)(f & 1), (uint8_t)((f >> 1) & 1), (uint8_t)radio_scanning(),
				(uint8_t)(rv.battery_mv && rv.battery < 15), (uint8_t)lit };
			led_step(&in, dt, &g, &r);
			if (r != r_on) { r_on = r; pin_out(PIN_LED_RED, r); }
			if (g != g_on) { g_on = g; pin_out(PIN_LED_GREEN, g); }
		}
		if (k != K_NONE || ptt_now || rv.rx) apo_ms = 0;
		else if (ui_apo_ms() && (apo_ms += dt) > ui_apo_ms()) { track_flush(); settings_flush(); power_off(); }
		if (ui_sleep_due() && !rf_transmitting()) { track_flush(); settings_flush(); power_off(); }	// 1.1: the sleep timer
		track_tick(dt);
		if (k == held) {
			if (k != K_NONE && ++count == 2) {
				if (!lit) { lit = 1; backlight(1); }
				else ui_key(k);
				held_ms = 0;
			} else if (k == K_UP || k == K_DOWN || k == K_P1 || k == K_P2) {
				held_ms += dt;
				if (held_ms > 500 && count % 8 == 0 && lit) ui_key(k);
			}
		} else {
			held = k;
			count = 0;
		}
	}
}
