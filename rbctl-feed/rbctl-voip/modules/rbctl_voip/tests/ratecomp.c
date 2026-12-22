/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Offline checks for the uplink clock adapter. A simulated board clock with a
 * fixed frequency error and arrival jitter feeds the adapter; a router timer
 * pops one frame per 20 ms into a model of baresip's transmit FIFO, which is
 * drained by its own 20 ms tick (random phase), as baresip 4.9 does. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ratecomp.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

static uint32_t lcg = 12345;
static unsigned rnd(unsigned n) { lcg = lcg * 1664525u + 1013904223u; return (lcg >> 8) % n; }

struct result {
	double wait_ms;			/* smoothed mean wait inside the adapter */
	unsigned long removed, added, padded, discarded, dry_ticks, tx_underruns_late, tx_underruns_all;
	size_t max_count;
	double router_rate;		/* frames handed to baresip per second */
};

/* ppm > 0: board clock faster than the router clock. compensate = 0 bypasses
 * the controller (frames still pass the FIFO), so drift shows up as growth. */
static int simulate(double ppm, unsigned jitter_us, unsigned wait_ms, int compensate, double seconds, struct result *r)
{
	struct ratecomp rc; ratecomp_init(&rc, wait_ms);
	int16_t in[RC_FRAME], out[RC_FRAME];
	for (unsigned i = 0; i < RC_FRAME; ++i) in[i] = (int16_t)(8000 * sin(i * 0.5));
	const double board_period = 20000.0 / (1.0 + ppm * 1e-6);
	const uint64_t t_end = (uint64_t)(seconds * 1e6), warm = t_end / 3;
	double board_t = 1000000;
	uint64_t arrival = 1000000 + rnd(jitter_us + 1), last_arrival = 0;
	uint64_t next_pop = 0; int popping = 0;
	uint64_t next_tx = 0; int tx_started = 0; long txq = 0;
	unsigned long popped_late = 0;
	memset(r, 0, sizeof(*r));
	for (;;) {
		/* Earliest of: board arrival, router pop, baresip tick. */
		uint64_t t = arrival; int ev = 0;
		if (popping && next_pop < t) { t = next_pop; ev = 1; }
		if (tx_started && next_tx < t) { t = next_tx; ev = 2; }
		if (t >= t_end) break;
		if (ev == 0) {
			if (!compensate) rc.acc = 0;
			if (ratecomp_push(&rc, t, in)) { popping = 1; next_pop = t + wait_ms * 1000ull; }
			board_t += board_period;
			uint64_t a = (uint64_t)board_t + rnd(jitter_us + 1);
			if (a <= last_arrival) a = last_arrival + 1;
			last_arrival = arrival = a;
			if (rc.count > r->max_count) r->max_count = rc.count;
		} else if (ev == 1) {
			if (!compensate) { rc.integ = 0; rc.rate = 0; }
			int k = ratecomp_pop(&rc, t, out);
			next_pop += 20000;
			if (k < 0) popping = 0;
			if (k == 0 && t > warm) ++r->dry_ticks;
			if (k == 1) {
				++txq; if (t > warm) ++popped_late;
				if (!tx_started) { tx_started = 1; next_tx = t + rnd(4000); }
			}
		} else {
			if (txq >= 1) --txq;
			else { ++r->tx_underruns_all; if (t > warm) ++r->tx_underruns_late; }
			next_tx += 20000;
		}
	}
	r->wait_ms = rc.smooth / 8.0;
	r->removed = rc.removed; r->added = rc.added; r->padded = rc.padded; r->discarded = rc.discarded;
	r->router_rate = popped_late / (seconds * (2.0 / 3.0));
	return 0;
}

int main(void)
{
	struct result r;

	/* Configuration limits. */
	{
		struct ratecomp rc;
		ratecomp_init(&rc, 1); CHECK(rc.wait_ms == 8);
		ratecomp_init(&rc, 9999); CHECK(rc.wait_ms == 100);
		ratecomp_init(&rc, 24); CHECK(rc.target == 192 && rc.limit == 192 + 3 * RC_FRAME);
		ratecomp_init(&rc, 32); CHECK(rc.target == 256 && rc.limit == 256 + 3 * RC_FRAME);
	}

	/* Start, normal pops, stall and restart. */
	{
		struct ratecomp rc; int16_t in[RC_FRAME], out[RC_FRAME];
		for (unsigned i = 0; i < RC_FRAME; ++i) in[i] = (int16_t)i;
		ratecomp_init(&rc, 24);
		CHECK(ratecomp_push(&rc, 1000000, in) == 1);		/* first push starts the timer */
		CHECK(ratecomp_push(&rc, 1020000, in) == 0);
		CHECK(ratecomp_pop(&rc, 1024000, out) == 1 && out[0] == 0 && out[159] == 159);
		CHECK(ratecomp_pop(&rc, 1044000, out) == 1);
		CHECK(ratecomp_pop(&rc, 1064000, out) == 0);		/* dry */
		CHECK(ratecomp_pop(&rc, 1084000, out) == 0);
		CHECK(ratecomp_pop(&rc, 1104000, out) == -1 && rc.reprimes == 1);
		CHECK(ratecomp_push(&rc, 2000000, in) == 1);		/* restart */
		CHECK(rc.count == RC_FRAME);
	}

	/* Reset keeps the learned rate and the counters, empties the FIFO. */
	{
		struct ratecomp rc; int16_t in[RC_FRAME] = {0};
		ratecomp_init(&rc, 32);
		ratecomp_push(&rc, 1000000, in);
		rc.integ = 1.5; rc.removed = 7;
		ratecomp_reset(&rc);
		CHECK(rc.integ == 1.5 && rc.removed == 7 && rc.count == 0 && !rc.running && rc.wait_ms == 32);
		CHECK(ratecomp_push(&rc, 2000000, in) == 1);
	}

	/* Burst: a flood of frames never grows the FIFO past its limit at a tick. */
	{
		struct ratecomp rc; int16_t in[RC_FRAME] = {0}, out[RC_FRAME];
		ratecomp_init(&rc, 24);
		ratecomp_push(&rc, 1000000, in);
		for (int i = 0; i < 40; ++i) ratecomp_push(&rc, 1000100 + i, in);
		CHECK(rc.count <= RC_CAP);
		CHECK(ratecomp_pop(&rc, 1024000, out) == 1);
		CHECK(rc.discarded > 0 && rc.count < rc.limit);
	}

	/* Drift in both directions with 6 ms arrival jitter. */
	static const double ppms[] = {0, 150, -150, 300, -300};
	for (unsigned i = 0; i < sizeof(ppms) / sizeof(*ppms); ++i) {
		CHECK(simulate(ppms[i], 6000, 32, 1, 1800, &r) == 0);
		printf("ppm %+5.0f: adapter wait %.1f ms, router rate %.3f/s, removed %lu added %lu padded %lu, discarded %lu, dry %lu, baresip underruns %lu (after warm-up %lu)\n",
		       ppms[i], r.wait_ms, r.router_rate, r.removed, r.added, r.padded, r.discarded, r.dry_ticks, r.tx_underruns_all, r.tx_underruns_late);
		CHECK(fabs(r.wait_ms - 32) < 3);
		CHECK(r.max_count <= 4 * RC_FRAME);
		CHECK(r.discarded == 0);
		CHECK(r.dry_ticks == 0);
		CHECK(r.tx_underruns_late == 0);
		CHECK(r.tx_underruns_all <= 1);	/* the start-up phase may straddle once */
		CHECK(fabs(r.router_rate - 50.0) < 0.01);
		if (ppms[i] > 0) CHECK(r.removed > r.added);
		if (ppms[i] < 0) CHECK(r.added > r.removed);
	}

	/* Without the controller the same fast board overflows the adapter. */
	CHECK(simulate(300, 6000, 32, 0, 1800, &r) == 0);
	printf("uncompensated +300 ppm: adapter wait %.1f ms, discarded %lu\n", r.wait_ms, r.discarded);
	CHECK(r.discarded > 0);
	/* Wide jitter (12 ms): a bigger wait keeps it clean. */
	CHECK(simulate(-200, 12000, 40, 1, 1800, &r) == 0);
	printf("jitter 12 ms, -200 ppm, wait 40: wait %.1f ms, padded %lu, dry %lu, discarded %lu\n", r.wait_ms, r.padded, r.dry_ticks, r.discarded);
	CHECK(r.dry_ticks == 0 && r.discarded == 0 && r.tx_underruns_late == 0);
	puts("ratecomp: ok");
	return 0;
}
