/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>
#include "ratecomp.h"

/* PI controller on the smoothed mean FIFO content. The plant is an
 * integrator (one removed sample lowers the mean by one) and the measurement
 * lags by about four seconds, so keep the gain low and the integral time
 * long. */
#define KP 0.05
#define KI (KP / 60.0)
#define MAXRATE 4.0		/* samples per second, about 500 ppm */
#define EMA 0.005		/* per tick, about 4 s */

static double clampd(double v, double lo, double hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

void ratecomp_init(struct ratecomp *rc, unsigned wait_ms)
{
	if (wait_ms < 8) wait_ms = 8;
	if (wait_ms > 100) wait_ms = 100;
	memset(rc, 0, sizeof(*rc));
	rc->wait_ms = wait_ms;
	rc->target = wait_ms * 8.0;
	/* Burst allowance: three frames above the target. */
	rc->limit = (size_t)rc->target + 3 * RC_FRAME;
}

void ratecomp_reset(struct ratecomp *rc)
{
	/* The learned rate offset belongs to the board/router pair, not to one
	 * stream: keep it, and the cumulative statistics. */
	rc->head = rc->count = 0;
	rc->running = rc->first_tick = 0;
	rc->empty_ticks = 0;
	rc->area = rc->acc = 0;
	rc->last_ev_us = rc->last_tick_us = 0;
	rc->smooth = rc->target;
}

static void account(struct ratecomp *rc, uint64_t now_us)
{
	if (rc->last_ev_us && now_us > rc->last_ev_us)
		rc->area += (double)rc->count * (double)(now_us - rc->last_ev_us);
	rc->last_ev_us = now_us;
}

static void put(struct ratecomp *rc, const int16_t *s, size_t n)
{
	size_t tail = (rc->head + rc->count) % RC_CAP;
	for (size_t i = 0; i < n; ++i) rc->buf[(tail + i) % RC_CAP] = s[i];
	rc->count += n;
}

static void drop_frame(struct ratecomp *rc)
{
	rc->head = (rc->head + RC_FRAME) % RC_CAP;
	rc->count -= RC_FRAME;
}

int ratecomp_push(struct ratecomp *rc, uint64_t now_us, const int16_t *in)
{
	int16_t tmp[RC_FRAME + 1];
	size_t n = RC_FRAME;
	account(rc, now_us);
	++rc->pushed;
	if (rc->acc >= 1.0 || rc->acc <= -1.0) {
		/* Spread the correction points over the frame so they never
		 * repeat at a fixed spot; merge or split two neighbours. */
		unsigned k = 8 + (rc->phase++ * 37u) % (RC_FRAME - 18);
		int16_t mid = (int16_t)(((int)in[k] + (int)in[k + 1]) / 2);
		memcpy(tmp, in, k * sizeof(*in));
		if (rc->acc >= 1.0) {
			tmp[k] = mid;
			memcpy(tmp + k + 1, in + k + 2, (RC_FRAME - k - 2) * sizeof(*in));
			n = RC_FRAME - 1; rc->acc -= 1.0; ++rc->removed;
		} else {
			tmp[k] = in[k]; tmp[k + 1] = mid;
			memcpy(tmp + k + 2, in + k + 1, (RC_FRAME - k - 1) * sizeof(*in));
			n = RC_FRAME + 1; rc->acc += 1.0; ++rc->added;
		}
		in = tmp;
	}
	if (!rc->running) {
		/* A leftover fragment from before a stall is stale. */
		rc->head = rc->count = 0;
		rc->running = 1; rc->first_tick = 1; rc->empty_ticks = 0;
		rc->area = 0; rc->last_ev_us = rc->last_tick_us = now_us;
		rc->smooth = rc->target;
		put(rc, in, n);
		return 1;
	}
	while (rc->count + n > RC_CAP) { drop_frame(rc); ++rc->discarded; }
	put(rc, in, n);
	return 0;
}

int ratecomp_pop(struct ratecomp *rc, uint64_t now_us, int16_t *out)
{
	account(rc, now_us);
	if (rc->first_tick) {
		rc->first_tick = 0;	/* the start-up wait is not representative */
	} else if (now_us > rc->last_tick_us) {
		double period = (double)(now_us - rc->last_tick_us);
		double dt = clampd(period / 1e6, 0.001, 0.1);
		rc->smooth += (rc->area / period - rc->smooth) * EMA;
		double e = rc->smooth - rc->target;
		rc->integ = clampd(rc->integ + KI * e * dt, -MAXRATE, MAXRATE);
		rc->rate = clampd(KP * e + rc->integ, -MAXRATE, MAXRATE);
		rc->acc += rc->rate * dt;	/* positive: remove samples */
	}
	rc->area = 0; rc->last_tick_us = now_us;
	/* More than the target holds: this only happens after a late frame or a
	 * burst. Discard the oldest instead of carrying the delay forever. */
	while (rc->count >= rc->limit) { drop_frame(rc); ++rc->discarded; }
	if (rc->count >= RC_FRAME - RC_PAD && rc->count < RC_FRAME) {
		/* One frame was shortened by a removal and the next has not
		 * arrived: stretch by repeating the last sample. */
		size_t have = rc->count;
		for (size_t i = 0; i < have; ++i) out[i] = rc->buf[(rc->head + i) % RC_CAP];
		for (size_t i = have; i < RC_FRAME; ++i) out[i] = out[have - 1];
		rc->head = (rc->head + have) % RC_CAP; rc->count = 0;
		rc->empty_ticks = 0; ++rc->popped; ++rc->padded;
		return 1;
	}
	if (rc->count < RC_FRAME) {
		++rc->underruns;
		if (++rc->empty_ticks >= RC_STALL_TICKS) {
			rc->running = 0; ++rc->reprimes;
			return -1;
		}
		return 0;
	}
	rc->empty_ticks = 0;
	for (size_t i = 0; i < RC_FRAME; ++i) out[i] = rc->buf[(rc->head + i) % RC_CAP];
	rc->head = (rc->head + RC_FRAME) % RC_CAP;
	rc->count -= RC_FRAME;
	++rc->popped;
	return 1;
}
