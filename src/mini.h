// SPDX-License-Identifier: GPL-3.0-or-later
// The few C library functions WaveX uses, its own (no libc on the radio)
#pragma once
#include <stddef.h>
// EA7JRS: a compiler barrier. The queues between the interrupts and the main loop mark their counts volatile but not
// their data, and the compiler may move ordinary stores and loads across a volatile access (more so at -O2): put
// before a count is moved, so a slot is written before it is handed over and read before it is given back
#ifdef _MSC_VER
#define WX_SYNC() do {} while (0)
#else
#define WX_SYNC() __asm__ volatile ("" ::: "memory")
#endif
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
char *strcpy(char *d, const char *s);
int strcmp(const char *a, const char *b);
char *strncpy(char *d, const char *s, size_t n);
