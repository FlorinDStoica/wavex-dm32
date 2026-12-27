#!/bin/sh
# The web emulator (wavexradio.com/dm32/try): the UI and radio code for WebAssembly. No codeplug, no private zone.
set -e
cd "$(dirname "$0")/.."
ui_sources=$(make -s --no-print-directory ui-sources)
mkdir -p build
clang --target=wasm32 -O2 -nostdlib -ffreestanding -DWASM -Iwasm/inc -Isrc -Wl,--no-entry -Wl,--export-memory -Wl,-z,stack-size=262144 -Wl,--strip-all \
 -o build/wavex-dm32.wasm wasm/web.c wasm/demo.c sim/sim_hw.c src/gfx.c $ui_sources src/gps.c src/geo.c src/region.c src/bandplan.c src/rds.c src/tonefind.c src/radio.c src/ssdv.c src/rs8.c src/chans.c src/chmode.c src/track.c src/settings.c src/repeaters.c src/contacts.c src/waypts.c src/aprs.c src/m17meta.c src/afsk.c src/ax25.c src/fx25.c src/il2p.c src/aprs_fmt.c src/pocsag.c src/flex.c src/same.c src/sstv.c src/sstvtx.c src/sats.c src/sgp4.c src/fmath.c src/mini.c src/analog.c src/wxtext.c src/crypt.c src/t3.c src/boot.c src/iddb.c src/inbox.c src/sonde/sonde.c src/sonde/sonde_modem.c src/sonde/sonde_vaisala.c src/sonde/sonde_dfm.c src/sonde/sonde_imet.c src/sonde/sonde_intl.c src/ism/ism433.c src/ism/ism433_bits.c src/ism/ism433_dec.c
