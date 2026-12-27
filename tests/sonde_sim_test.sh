#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Simulated 403.000 MHz RSonde RF baseband signal tests in the PC simulator.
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

# RSonde @ 403.000 MHz (A_SONDE = 52 -> open:252)
check "RSonde 403.000 MHz RS41-SG" \
	"gpsat:44.4000,26.1000 open:252 sondeair:rs41 sondestat" \
	"SONDE|RS41-SG|S4310512|4442680|2610249|12449|11|1|" \
	"build/sim_sonde403_rs41.rgb565"

# Switch RSonde type: RS41(0) -> RS92(1) -> DFM(2) -> M10(3) via p2
check "RSonde 403.000 MHz DFM17" \
	"gpsat:44.4000,26.1000 open:252 p2 p2 sondeair:dfm sondestat" \
	"SONDE|DFM17|DFM-00074565|" \
	"build/sim_sonde403_dfm.rgb565"

check "RSonde 403.000 MHz M10" \
	"gpsat:44.4000,26.1000 open:252 p2 p2 p2 sondeair:m10 sondestat" \
	"SONDE|M10|M10-123456|4500000|2250000|12345|10|1|" \
	"build/sim_sonde403_m10.rgb565"

check "RSonde 403.000 MHz iMet-4" \
	"gpsat:44.4000,26.1000 open:252 p2 p2 p2 p2 p2 sondeair:imet4 sondestat" \
	"SONDE|iMet-4|iMet-4|4442679|2610250|5500|9|2|" \
	"build/sim_sonde403_imet4.rgb565"

check "RSonde 403.000 MHz History Page" \
	"gpsat:44.4000,26.1000 open:252 sondeair:rs41 p2 p2 sondeair:dfm p2 sondeair:m10 ok down sondehist" \
	"SONDEHIST|3|M10:M10-123456,DFM17:DFM-00074565,RS41-SG:S4310512|" \
	"build/sim_sonde403_hist.rgb565"

check "RSonde 403.000 MHz History Clear" \
	"gpsat:44.4000,26.1000 open:252 sondeair:rs41 ok * sondehist" \
	"SONDEHIST|0||" \
	"build/sim_sonde403_hist_clr.rgb565"

if [ "${SHOT:-0}" = "1" ]; then
	python3 tools/shot.py build/sonde_sim_preview.png build/sim_sonde403_rs41.rgb565 build/sim_sonde403_hist.rgb565
fi

echo "$n checks, $fails failed"
[ $fails = 0 ]
