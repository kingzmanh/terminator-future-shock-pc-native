/* src/rt/bisect.c - derived-value bisect for test runs */
#pragma once
#define RT_BISECT_W 4
int rt_bisect(const u32 (*grp)[RT_BISECT_W], int ng, void (*setup_ref)(void *), void (*setup_cur)(void *), void *ctx);
