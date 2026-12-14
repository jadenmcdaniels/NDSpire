#ifndef APP_STATE_TIMING_H
#define APP_STATE_TIMING_H

#include <stdint.h>

enum state_phase {
    STATE_WAIT, STATE_CLAIM, STATE_STAGE, STATE_PAYLOAD, STATE_COMMIT, STATE_THUMB, STATE_PHASES
};

/* One operation, in the gameplay logger's clock. The mask distinguishes a
 * phase that took less than a millisecond from one that was never reached. */
typedef struct state_timing {
    uint32_t (*clock)(void);
    uint32_t io, extra, deferred;
    uint32_t ticks[STATE_PHASES];
    unsigned ran;
} state_timing;

static inline uint32_t state_now(const state_timing *timing)
{
    return timing && timing->clock ? timing->clock() : 0;
}

static inline void state_elapsed(state_timing *timing, enum state_phase phase, uint32_t start)
{
    if (timing && timing->clock) {
        timing->ticks[phase] += state_now(timing) - start;
        timing->ran |= 1u << phase;
    }
}

#endif
