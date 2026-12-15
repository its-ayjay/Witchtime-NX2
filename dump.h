/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

#ifndef WT_ROOT
#define WT_ROOT "sdmc:/switch/witchtime"
#endif
#define WT_DUMP WT_ROOT "/b3-dump"

typedef void (*WtLog)(const char *fmt, ...);

typedef struct {
    int ok;              /* every required file is there and main is the expected build */
    uint64_t main_span;  /* bytes of memory the image needs, page aligned; 0 if unreadable */
    uint64_t sdk_span;
} WtDump;

WtDump wt_dump_check(const char *dir, WtLog log);

/* The Old Picture Book (program1/): optional to the game, so it never fails the dump. */
int wt_program1_check(const char *dir, WtLog log);
