/* heartbeat.c — the heartbeat log line and the sampling profiler's clock,
 * for platforms that drive them from a native thread (the Xbox 360: a
 * native thread must not read the runtime's counters itself, they are kept
 * little-endian there; it calls this every millisecond instead).  The PS
 * Vita has the same loop in vita/plat_vita.c. */
#include "plat.h"
#include "prof.h"

void rt_log(const char *fmt, ...);
extern volatile unsigned int g_recomp_last, g_dbg_presents, g_dbg_polls;
extern unsigned int g_cur_func;

void heartbeat_tick(void)
{
    static unsigned int t_hb, t_prof, started;
    unsigned int t = plat_time_ms();
    if (!started) { started = 1; t_hb = t_prof = t; }
    prof_sample();
    if (t - t_hb >= 2000) {
        t_hb = t;
        rt_log("hb t=%u presents=%u polls=%u fn=%08x lifted=%08x\n", t,
               g_dbg_presents, g_dbg_polls, g_recomp_last, g_cur_func);
    }
    if (t - t_prof >= 4000) {
        t_prof = t;
        prof_report(g_dbg_presents);
    }
}
