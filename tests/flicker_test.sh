#!/bin/sh
# Copyright (C) 2026 Manuel - EA7JRS. SPDX-License-Identifier: GPL-3.0-or-later
# Issue #74: the screens that change by themselves (each second or so) must not clear a part before drawing it again;
# the panel has no frame buffer, so a cleared part shows as a blink. SIM_FLICKER counts the pixels a redraw sets to a
# colour they had neither before nor after. Needs build/sim (make sim).
sim=${SIM:-build/sim}; fails=0; n=0
check() { n=$((n+1)); got=$(SIM_FLASH=/nonexistent SIM_FLICKER=1 SIM_POKE="${3:-}" $sim "$2" /tmp/flicker_test.rgb565 | tail -1)
	case "$got" in "flicker: 0 pixels"*) echo "ok   $1";; *) echo "FAIL $1: $got"; fails=$((fails+1));; esac; }
check "home, no GPS" "t:4000"
scroll="watchkeys up down down down down down down up up up up up"
check "Settings, scroll and wrap" "open:998 $scroll"
check "Settings submenu" "open:998 ok $scroll"
check "Tools, scroll and wrap" "open:18 $scroll"
check "Channels, scroll and wrap" "open:5 $scroll"
check "Zones, checked and unchecked" "open:4 watchkeys down up" "x26=1,m0=145500000"
check "home with a fix (the GPS card each second)" "gps t:4000"
check "home, transmitting and back" "PTT t:2000 PTTUP t:1500"
check "home, scanning" "# t:3000"
check "Radio check" "open:109 t:4000"
check "GPS, searching" "open:217 t:4000"
check "GPS with a fix" "gps open:217 t:4000"
check "P25 app" "gps open:200 t:3000"
check "Clock and stopwatch" "gps open:214 ok t:3000"
check "Clock, the radio's clock page with the seconds ticking (PR #157)" "gps open:214 up run:1 run:1"
check "DMR check" "open:110 t:3000"
# 1.5: the compass page, Waypoints (a point saved 1 km away) and APRS My beacon
check "Compass" "gps open:217 down t:4000"
check "Waypoints with a point" "gps open:104 t:6000" "x230=64,x231=34,x232=62,x233=0,x234=180,x235=23,x236=143,x237=255"
check "APRS My beacon" "gps mycall open:207 t:1500 tap:2 t:4000"
check "Weather (NOAA)" "gps open:209 t:4000"
check "Hunt" "gps open:221 t:4000"
check "Hunt, fox mode" "gps open:221 t:300 tap:# t:3000"
check "Hunt with its list of finds" "gps open:221 t:16000 quiet st:0,446006250,-60 t:16000 st:0,462562500,-75 t:16000"
check "Signal graph" "gps open:223 t:4000"
check "S-meter" "gps open:231 t:4000"
check "Freq counter" "gps open:239 t:4000"
# FM radio: the station's lines each second, tuning and typing, the presets and back, and a toast going away (it used
# to clear the whole card each second, and the whole screen after "Saved as a preset")
check "FM radio playing" "open:211 t:300 ok t:300 watchkeys t:4000"
check "FM radio, seek, 0.1 MHz and typing" "open:211 t:300 ok t:300 watchkeys up t:2000 p2 t:1500 1 0 t:500 * t:300"
check "FM radio, a preset saved (the toast going)" "open:211 t:300 ok t:300 # t:3000"
check "FM radio, the presets and back" "open:211 t:300 ok t:300 # t:300 p2 # t:3000 watchkeys * t:300 down up t:300 back t:300 * t:300 * t:300 * t:300 * t:300 back t:300"
# 1.6 + Chats: what blinked on the radio (David Arroyo). The PIN typed (x190 Power-on PIN on, x200..204 the PIN 1234), the
# Digital and MESSAGES lists, Dual watch's keys, the clock being set (drawn every second), the Games menu, the Call
# app's contacts, typing in Text and in a chat (the texts above it), the Pager's keys, the Inbox, and a toast going
check "PIN typed and a digit taken back, a wrong PIN" "t:300 watchkeys 1 t:200 2 t:200 back t:200 3 t:200 4 t:200 5 t:3000" "v0=0,v1=4,x254=3,x190=1,x200=165,x201=49,x202=50,x203=51,x204=52"
check "Digital list" "open:249 t:300 watchkeys down t:200 down t:200 up t:200 up"
check "MESSAGES list" "open:247 t:300 watchkeys down t:200 down t:200 up"
check "Dual watch: on, its channel, its zone" "open:213 t:300 watchkeys ok t:500 down t:500 up t:500 p2 t:500 ok t:500"
check "Clock, setting the time" "open:214 t:300 down t:300 watchkeys t:3000 1 t:1500 2 t:1500"
check "Games menu" "open:222 t:300 watchkeys down t:200 down t:200 up"
check "Call app, its contacts" "open:203 ok 5 6 6 6 7 7 7 7 3 3 down 2 4 3 1 1 1 1 ok back t:2000 open:203 ok 2 6 6 2 down 2 4 3 1 1 1 2 ok back t:2000 open:203 ok 7 7 7 7 2 2 6 6 down 2 4 3 1 1 1 3 ok back t:2000 open:203 ok 2 2 3 3 down 2 4 3 1 1 1 4 ok back t:2000 open:203 ok 6 6 6 2 down 2 4 3 1 1 1 5 ok back t:2000 back t:300 open:226 t:300 p1 t:200 p1 t:3000 flkreset watchkeys down t:200 down t:200 down t:200 down t:200 down t:200 up"
check "Text, typing" "open:216 t:300 watchkeys 2 t:1200 3 t:300 * t:300 p2"
check "A new chat, typing (No texts yet)" "open:250 ok 2 4 3 1 1 1 1 ok t:300 watchkeys 2 t:1200 3 t:1200 * t:300 back"
check "A chat, typing under its texts" "myid:1234567 dmrmsg:2431111,1234567,0,HI_THERE open:250 down ok t:300 watchkeys 2 t:1200 3 t:1200 * t:300 back"
check "Inbox, scrolling" "myid:1234567 dmrmsg:2431111,1234567,0,HI dmrmsg:7654321,214,1,QRV open:248 t:300 watchkeys down t:200 up"
check "Pager: its channel and the capcode filter" "open:212 t:300 watchkeys p2 t:300 p1 t:300 1 t:300 2 t:300 * t:300 #"
check "Apps screen, turning the page (0, Up, Down from the dock)" "t:300 ok t:300 watchkeys 0 t:300 0 t:300 0 t:300 up t:300 up t:300 down t:300 down t:300 down t:300 down"
check "Apps screen, the page with MESSAGES' red badge" "myid:1234567 dmrmsg:2431111,1234567,0,HI t:300 ok t:300 watchkeys 0 t:300 0 t:300 0 t:300 0"
check "FM radio, a preset tuned" "open:211 t:300 ok t:300 # t:300 p2 # t:3000 * t:300 watchkeys ok t:2000"
check "ISM433 monitor live refresh and channel step" "open:253 t:300 watchkeys down t:300 up t:1500"
check "ISM433 channels menu scroll" "open:253 # t:200 watchkeys down t:200 down t:200 up"
check "ISM433 config menu scroll and toggle" "open:253 ok t:200 watchkeys down t:200 down t:200 ok t:200 up"
check "ISM433 history scroll" "open:253 ismair:nexus down ismair:oregon p1 t:200 watchkeys down t:200 up t:1200"
echo "$n checks, $fails failed"; [ $fails = 0 ]
