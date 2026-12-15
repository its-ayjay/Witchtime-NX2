/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "dump.h"

/* Opens the GPU, reports it, then fills the screen (green if ok_so_far, else red) until + is pressed. */
void wt_screen_test(WtLog say, int ok_so_far);
