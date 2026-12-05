/* Sequencer clock, see seq.h. */
#include "seq.h"
#include "mdx.h"
#include "hw.h"

#define OPM_RATE    62500u          /* OPM samples per second */

static volatile int      running;
static volatile uint32_t next_tick; /* OPM sample count of the next Timer-B tick */

void seq_start(uint32_t first_tick)
{
    running = 0;
    __asm volatile ("dsb" ::: "memory");
    next_tick = first_tick;
    __asm volatile ("dsb" ::: "memory");
    running = 1;
}

/* The main loop only runs while no PendSV handler is active (it is the
 * lowest exception priority and never preempted by the thread), so once the
 * flag is clear no tick can be in progress or start. */
void seq_stop(void)
{
    running = 0;
    __asm volatile ("dsb\n isb" ::: "memory");
}

void seq_resume(uint32_t delay)
{
    seq_start(next_tick + delay);
}

void seq_isr(void)
{
    if (running && (int32_t)(OPM_SAMPLES - next_tick) >= 0)
        SCB_ICSR = SCB_ICSR_PENDSVSET;
}

/* Runs all ticks that are due. Falls back in step after a long stall
 * (interrupts off for a long time) instead of racing to catch up. */
void seq_poll(void)
{
    if (!running)
        return;
    uint32_t t = next_tick;
    for (int n = 0; n < 8; n++) {
        if ((int32_t)(OPM_SAMPLES - t) < 0) {
            next_tick = t;
            return;
        }
        mdx_tick();
        t += mdx_tick_samples();
    }
    if ((int32_t)(OPM_SAMPLES - t) > (int32_t)(OPM_RATE / 10u))
        t = OPM_SAMPLES;
    next_tick = t;
}
