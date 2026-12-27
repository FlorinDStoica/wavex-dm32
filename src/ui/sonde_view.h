// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

void sonde_ui_open(void);
void sonde_ui_leave(void);
int  sonde_ui_back(void);
void sonde_ui_draw_full(void);
void sonde_ui_key(int k);
void sonde_ui_tick(uint32_t ms);
