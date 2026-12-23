/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RBCTL_RATECOMP_H
#define RBCTL_RATECOMP_H
#include <stddef.h>
#include <stdint.h>

/* Uplink clock adapter: board PCM clock -> router clock.
 *
 * The board produces 160-sample frames on its own sample clock. baresip 4.9
 * drains its transmit FIFO on the router's monotonic clock, has no adaptive
 * mode there, and drops or skips data when that FIFO is written in bursts. A
 * small frequency difference therefore grows into delay or periodic gaps.
 *
 * This object owns a FIFO in front of baresip. Board frames are pushed as
 * they arrive; a router-clock timer pops exactly one frame per 20 ms and
 * hands it to baresip like any ordinary audio source. Both ends of this FIFO
 * are visible, so its mean content is measured exactly (it equals 8 samples
 * per millisecond times the mean time a frame waits, Little's law). A slow PI
 * controller holds that mean at the target by adding or removing single
 * samples, merged with their neighbours, which is inaudible at the few hundred
 * ppm that crystals differ by. Two guards cover bursts (drop the oldest frame)
 * and board stalls (stop, then restart with a fresh delay).
 */
enum {
	RC_FRAME = 160,		/* samples per frame (20 ms at 8 kHz) */
	RC_TICK_MS = 20,
	RC_STALL_TICKS = 3,	/* consecutive empty ticks that mean a stall */
	RC_PAD = 4,		/* shortfall at a tick that is stretched, samples */
	RC_CAP = 24 * RC_FRAME	/* FIFO capacity, samples */
};

struct ratecomp {
	/* configuration */
	unsigned wait_ms;	/* wanted mean wait of a frame in the FIFO */
	double target;		/* wanted time-average content, samples */
	size_t limit;		/* content at a tick that makes the oldest frame go */
	/* FIFO */
	int16_t buf[RC_CAP];
	size_t head, count;
	/* controller */
	double smooth, integ, acc, rate, area;
	uint64_t last_ev_us, last_tick_us;
	unsigned empty_ticks, phase;
	int running, first_tick;
	/* statistics */
	uint64_t pushed, popped, removed, added, padded, discarded, underruns, reprimes;
};

/* wait_ms: mean time a board frame waits before it is handed to baresip,
 * clamped to 8..100. It must exceed the arrival jitter peak: a frame that
 * arrives after its tick misses it. Recommended default: 32 ms. */
void ratecomp_init(struct ratecomp *rc, unsigned wait_ms);

/* New stream (call start, re-INVITE, fax bypass): empty the FIFO and stop.
 * Keeps the configuration, the learned rate offset and the statistics. */
void ratecomp_reset(struct ratecomp *rc);

/* A board frame (RC_FRAME samples) arrived at now_us (monotonic, µs).
 * Returns nonzero when this push starts, or restarts, the stream: the caller
 * must then arm a timer for rc->wait_ms and call ratecomp_pop from it every
 * RC_TICK_MS. */
int ratecomp_push(struct ratecomp *rc, uint64_t now_us, const int16_t *in);

/* Router tick. Returns 1 and fills out (RC_FRAME samples) when a frame is
 * ready, 0 when the FIFO ran dry (nothing to deliver this tick) and -1 after
 * RC_STALL_TICKS dry ticks: stop the timer; the next push restarts it. */
int ratecomp_pop(struct ratecomp *rc, uint64_t now_us, int16_t *out);

#endif
