// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Manuel - EA7JRS
// WaveX DM-32, APRS+: working RAM shared by the digital voice receivers that run one at a time (radio.c's tap_mode
// picks one): M17's Codec 2 decoder (m17.c), D-STAR's MBE coder (dstar.c, receive and transmit: D-STAR is simplex)
// and P25's frame bits (p25.c). Each takes it (dvmem_owner) and starts clean when it finds another had it. Weak, so
// that a host test of one module links alone. DMR, YSF and NXDN keep their own (DMR can run beside another mode).
#pragma once
#include <stdint.h>
#define DVMEM_N 11648
enum { DV_NONE, DV_M17, DV_DSTAR, DV_P25, DV_SONDE, DV_ISM433 };
#ifdef _MSC_VER
__declspec(selectany) uint8_t dvmem[DVMEM_N];
__declspec(selectany) uint8_t dvmem_owner;
#else
__attribute__((weak, aligned(8))) uint8_t dvmem[DVMEM_N];
__attribute__((weak)) uint8_t dvmem_owner;
#endif
