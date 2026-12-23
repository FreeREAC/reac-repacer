// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>

/* pace_one() on a dry ring — gap concealment, and the switch that turns it off.
 *
 * With concealment on (the default) an underrun still puts a frame in the slot: the
 * last one, under the next counter. With --no-plc the manual promises that "a ring
 * underrun leaves the slot empty". Both are pinned here on the daemon's own function
 * (this file includes tools/reac_repacer.c with main renamed, as test_retarget.c
 * does), one tick at a time:
 *
 *   - concealment on:  one underrun = one send, and the output counter moves on;
 *   - concealment off: one underrun = no send, and the output counter stays, so the
 *     next real frame continues the sequence the receiver last saw;
 *   - either way the underrun is counted.
 *
 * The stream's output descriptor is closed, so a send is observed as the attempt the
 * daemon counts: a frame sent (plc) or a send that failed (txerr).
 */

#define main repacer_main
#include "../tools/reac_repacer.c"
#undef main

static int fails;
#define CHK(cond) do { \
	if (!(cond)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

/* a started port whose ring is dry and which has one frame to repeat */
static struct stream *dry_port(void)
{
	static uint8_t slots[4][SLOT_SZ];
	static uint16_t lens[4];
	struct stream *s = &streams[0];
	memset(s, 0, sizeof *s);
	s->slot_buf = slots;
	s->slot_len = lens;
	lens[0] = 1492;
	slots[0][12] = 0x88; slots[0][13] = 0x19;
	s->IN.fd = -1; s->OUT.fd = -1;
	s->n_rx = 1;              /* it has seen input */
	s->started = 1;           /* and passed its prefill */
	s->occ_cap = 64;
	s->have_last = 1; s->last_idx = 0;
	s->emit_ctr = 100;
	return s;
}

static unsigned long long sends(const struct stream *s)
{
	return s->n_plc + s->n_txerr;
}

int main(void)
{
	int active = 0;

	/* concealment on: the slot is filled */
	g_plc = 1;
	struct stream *s = dry_port();
	pace_one(s, &active, 1, 1, 1);
	CHK(s->n_underrun == 1);
	CHK(sends(s) == 1);
	CHK(s->emit_ctr == 101);

	/* concealment off: the slot stays empty */
	g_plc = 0;
	s = dry_port();
	for (int i = 0; i < 5; i++)
		pace_one(s, &active, 1, 1, 1);
	CHK(s->n_underrun == 5);
	CHK(sends(s) == 0);
	CHK(s->emit_ctr == 100);
	g_plc = 1;

	if (fails) { fprintf(stderr, "test_plc: %d failure(s)\n", fails); return 1; }
	printf("test_plc: ok\n");
	return 0;
}
