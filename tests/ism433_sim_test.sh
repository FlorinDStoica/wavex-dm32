#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Simulated 433.9200 MHz ISM433 RF baseband signal tests in the PC simulator.
# Needs build/sim (make sim).
set -e
sim=${SIM:-build/sim}
fails=0; n=0

check() {
	n=$((n+1))
	got=$(SIM_FLASH=/nonexistent $sim "$2" "$4")
	case "$got" in
		*"$3"*) echo "ok   $1" ;;
		*) echo "FAIL $1"; echo "  got  $got"; echo "  want *$3*"; fails=$((fails+1)) ;;
	esac
}

# ISM433 @ 433.9200 MHz (A_ISM433 = 47 -> open:247)
check "ISM433 433.9200 MHz Nexus-TH" \
	"open:247 ismair:nexus ismstat" \
	"ISM|Nexus-TH|0x42|225|50|1|1|" \
	"build/sim_ism433_nexus.rgb565"

check "ISM433 433.9200 MHz Oregon v2.1" \
	"open:247 ismair:oregon ismstat" \
	"ISM|Oregon-THGR122N|0xA4|225|50|1|1|" \
	"build/sim_ism433_oregon.rgb565"

check "ISM433 433.9200 MHz Prologue-TH" \
	"open:247 ismair:prologue ismstat" \
	"ISM|Prologue-TH|0x52|225|50|1|1|" \
	"build/sim_ism433_prologue.rgb565"

check "ISM433 433.9200 MHz EV1527" \
	"open:247 ismair:ev1527 ismstat" \
	"ISM|EV1527-Remote|0xA55A0|-32768|255|0|1|" \
	"build/sim_ism433_ev1527.rgb565"

# Switch to channel 8 (2-FSK 4k8): 2 steps up from ch 0 (wraps 0->9->8)
check "ISM433 433.9200 MHz 2-FSK 4800" \
	"open:247 up up ismair:fsk4800 ismstat" \
	"ISM|FSK-NB-TH|0x42|225|50|1|1|" \
	"build/sim_ism433_fsk.rgb565"

check "ISM433 433.9200 MHz History Page" \
	"open:247 down ismair:nexus down ismair:oregon down down down down down ismair:prologue p1 down ismhist" \
	"ISMHIST|3|Prologue-TH,Oregon-THGR122N,Nexus-TH|" \
	"build/sim_ism433_hist.rgb565"

check "ISM433 433.9200 MHz History Clear" \
	"open:247 ismair:nexus ismair:oregon p1 * ismhist" \
	"ISMHIST|0||" \
	"build/sim_ism433_hist_clr.rgb565"

if [ "${SHOT:-0}" = "1" ]; then
	python3 tools/shot.py build/ism433_sim_preview.png build/sim_ism433_nexus.rgb565 build/sim_ism433_hist.rgb565
fi

echo "$n checks, $fails failed"
[ $fails = 0 ]
