// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

void ism_ui_open(void);
void ism_ui_leave(void);
int  ism_ui_back(void);
void ism_ui_draw_full(void);
void ism_ui_key(int k);
void ism_ui_knob(int dir);
void ism_ui_tick(uint32_t ms);
