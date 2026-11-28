/* Derived-value bisect (testing): find which of an engine's derived values a
 * rendering change breaks.
 *
 * An engine setup (a view setup like Future Shock's 503d70) computes many
 * values from a few raw ones and patches them into variables and code.  When
 * a new raw value (wider half width, N x scale...) breaks the picture, run
 * the setup both ways and put GROUPS of the results back, one group per test
 * run, until the picture is right - that names the value to handle.
 *
 *   static const u32 grp[][RT_BISECT_W] = {     // up to 4 addresses a group, 0 = unused
 *       {0x48506c}, {0x485070, 0x506e9d}, {0x5301ab}, ...
 *   };
 *   ... in the game's setup:
 *   if (!rt_bisect(grp, sizeof grp / sizeof grp[0], setup_43, setup_wide, ctx))
 *       setup_wide(ctx);                          // normal path
 *
 * <ENV>BISECT=mask (hex): groups whose bit is set get the REFERENCE value
 * (setup_ref), the rest keep the CURRENT one (setup_cur).
 * <ENV>BISECTREV=1: the reverse - start from the reference and give the
 * masked groups the current value (when the reference picture is right and
 * you look for the group that breaks it).
 * <ENV>BISECTLOG=1: the first time, log every group's two values.
 * Returns 0 when <ENV>BISECT is not set (nothing done).
 * Compare pictures with tools/cmpwide.py (counts differing pixels).
 */
#include <stdlib.h>
#include "rt.h"
#include "bisect.h"

int rt_bisect(const u32 (*grp)[RT_BISECT_W], int ng, void (*setup_ref)(void *), void (*setup_cur)(void *), void *ctx)
{
    static int init, rev, logit;
    static unsigned mask;
    if (!init) {
        const char *m = getenv(ENV("BISECT"));
        mask = m ? (unsigned)strtoul(m, NULL, 16) : 0;
        rev = getenv(ENV("BISECTREV")) != NULL;
        logit = getenv(ENV("BISECTLOG")) != NULL;
        init = 1;
    }
    if (!mask) return 0;
    if (ng > 32) ng = 32;
    u32 first[32][RT_BISECT_W];
    void (*a)(void *) = rev ? setup_cur : setup_ref, (*b)(void *) = rev ? setup_ref : setup_cur;
    a(ctx);
    for (int g = 0; g < ng; g++)
        for (int k = 0; k < RT_BISECT_W; k++) first[g][k] = grp[g][k] ? RD32(grp[g][k]) : 0;
    b(ctx);
    if (logit) {
        logit = 0;
        for (int g = 0; g < ng; g++)
            for (int k = 0; k < RT_BISECT_W && grp[g][k]; k++)
                rt_log("bisect: group %d (bit %x) %08x: %s %08x, %s %08x\n", g, 1u << g, grp[g][k],
                       rev ? "current" : "reference", first[g][k], rev ? "reference" : "current", RD32(grp[g][k]));
    }
    for (int g = 0; g < ng; g++)
        if (mask >> g & 1)
            for (int k = 0; k < RT_BISECT_W; k++)
                if (grp[g][k]) WR32(grp[g][k], first[g][k]);
    return 1;
}
