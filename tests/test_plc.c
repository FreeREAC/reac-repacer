// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>

/* pace_one() on a dry ring — gap concealment, its end, and the switch that turns it off.
 *
 * An underrun still puts a frame in the slot, because a missed slot is the stall a box
 * clicks on. What that frame carries depends on how long the ring has been dry. Pinned
 * here on the daemon's own function (this file includes tools/reac_repacer.c with main
 * renamed, as test_retarget.c does), one tick at a time, on the bytes it hands to
 * sendto():
 *
 *   - a gap starts with the last frame at its own level, under the next counter;
 *   - over 200 packets the repeats get quieter, and after them the audio is silence: a
 *     12-sample block repeated for ever is a steady tone. The frames go on, one a slot,
 *     each under the next counter and whole to its end marker, so the box stays locked;
 *   - a control frame is not sent a second time: its repeat is an audio frame, and it
 *     goes silent like any other;
 *   - the first real frame after a gap goes out as it came, and the next gap starts at
 *     full level again;
 *   - with --no-plc an underrun sends nothing and the output counter stays, so the next
 *     real frame continues the sequence the receiver last saw;
 *   - in the mute of a rate change every frame that goes out is silent, one that carries a
 *     command too, and each is still whole to its end marker with its command as it came.
 */

#define sendto test_sendto
#define main repacer_main
#include "../tools/reac_repacer.c"
#undef main
#undef sendto

#define NCH     40
#define LEN     (REAC_AUDIO_OFFSET + NCH * 36 + 2)
#define REPEATS 200            /* packets a gap repeats before it is silent */

static int fails;
#define CHK(cond) do { \
	if (!(cond)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

/* what the daemon sent: the last frame, and how many */
static uint8_t g_out[SLOT_SZ];
static size_t g_out_len;
static unsigned g_sends;

ssize_t test_sendto(int fd, const void *buf, size_t n, int flags, const struct sockaddr *to, socklen_t tl)
{
	(void)fd; (void)flags; (void)to; (void)tl;
	memcpy(g_out, buf, n);
	g_out_len = n;
	g_sends++;
	return (ssize_t)n;
}

static uint8_t g_slots[4][SLOT_SZ];
static uint16_t g_lens[4];

/* a whole 40-channel frame of the given type, every channel at `level` */
static void put_frame(int slot, uint8_t t0, uint8_t t1, int32_t level)
{
	uint8_t *f = g_slots[slot];
	int32_t v[REAC_SAMPLES_PER_PKT];
	memset(f, 0, SLOT_SZ);
	memset(f, 0xff, 6);
	f[12] = 0x88; f[13] = 0x19;
	g_lens[slot] = LEN;
	for (int s = 0; s < REAC_SAMPLES_PER_PKT; s++)
		v[s] = (s & 1) ? -level : level;
	for (int ch = 0; ch < NCH; ch++)
		rp_slot_write(f, LEN, ch, v);
	f[16] = t0; f[17] = t1;
	if (t0 || t1)
		memset(f + 18, 0xa5, 32);      /* a control block */
	f[LEN - 2] = REAC_END_MARKER_0;
	f[LEN - 1] = REAC_END_MARKER_1;
}

/* a started port whose ring is dry and whose last frame is slot 0 */
static struct stream *dry_port(void)
{
	struct stream *s = &streams[0];
	memset(s, 0, sizeof *s);
	s->slot_buf = g_slots;
	s->slot_len = g_lens;
	s->IN.fd = -1; s->OUT.fd = -1;
	s->n_rx = 1;              /* it has seen input */
	s->started = 1;           /* and passed its prefill */
	s->occ_cap = 64;
	s->have_last = 1; s->last_idx = 0;
	s->r_head = s->r_tail = 1;
	s->emit_ctr = 100;
	g_sends = 0;
	return s;
}

static void tick(struct stream *s)
{
	int active = 0;
	pace_one(s, &active, 1, 1, 1);
}

/* the loudest sample of the frame sent, read as an audio frame; -1 = it is none */
static int32_t loudest(void)
{
	int32_t v[REAC_SAMPLES_PER_PKT], top = 0;
	for (int ch = 0; ch < NCH; ch++) {
		if (!rp_slot_read(g_out, g_out_len, ch, v))
			return -1;
		for (int s = 0; s < REAC_SAMPLES_PER_PKT; s++)
			if (abs(v[s]) > top) top = abs(v[s]);
	}
	return top;
}

static int whole(void)
{
	return g_out_len == LEN && g_out[LEN - 2] == REAC_END_MARKER_0 && g_out[LEN - 1] == REAC_END_MARKER_1;
}

static void test_gap_fades_to_silence(void)
{
	const int32_t level = 4000000;
	put_frame(0, 0, 0, level);
	struct stream *s = dry_port();

	tick(s);                                   /* the first repeat is the frame itself */
	CHK(g_sends == 1);
	CHK(rp_counter(g_out) == 100);
	CHK(memcmp(g_out + 16, g_slots[0] + 16, LEN - 16) == 0);

	int32_t before = level;
	int louder = 0, broken = 0;
	for (unsigned i = 1; i < REPEATS; i++) {
		tick(s);
		int32_t now = loudest();
		if (now < 0 || now > before) louder++;
		if (!whole() || rp_counter(g_out) != 100 + i) broken++;
		before = now;
	}
	CHK(louder == 0);
	CHK(broken == 0);
	CHK(before > 0 && before <= level / 100);  /* the last repeat is all but gone */

	int heard = 0;
	for (unsigned i = REPEATS; i < REPEATS + 5000; i++) {
		tick(s);
		if (loudest() != 0) heard++;
		if (!whole() || rp_counter(g_out) != 100 + i) broken++;
	}
	CHK(heard == 0);                           /* silence, for as long as it lasts */
	CHK(broken == 0);                          /* and still one whole frame a slot */
	CHK(g_sends == REPEATS + 5000);
	CHK(s->n_underrun == REPEATS + 5000);
	CHK(s->n_plc == REPEATS);                  /* repeats and silence are counted apart */
	CHK(s->n_silent == 5000);
}

static void test_control_frame_is_not_repeated(void)
{
	put_frame(0, 0xcd, 0xea, 4000000);
	struct stream *s = dry_port();
	int control = 0, block = 0;
	for (unsigned i = 0; i < REPEATS + 10; i++) {
		tick(s);
		if (g_out[16] || g_out[17]) control++;
		for (int b = 18; b < REAC_AUDIO_OFFSET; b++)
			if (g_out[b]) block++;
	}
	CHK(control == 0);
	CHK(block == 0);
	CHK(loudest() == 0);
	CHK(whole());
}

static void test_real_frame_ends_the_gap(void)
{
	put_frame(0, 0, 0, 4000000);
	put_frame(1, 0, 0, 3000000);
	struct stream *s = dry_port();
	for (unsigned i = 0; i < REPEATS + 10; i++)
		tick(s);
	s->r_tail = 2;                             /* one frame arrives */
	tick(s);
	CHK(memcmp(g_out + 16, g_slots[1] + 16, LEN - 16) == 0);
	CHK(rp_counter(g_out) == 100 + REPEATS + 10);
	tick(s);                                   /* and the next gap starts over */
	CHK(loudest() == 3000000);
}

static void test_no_plc_leaves_the_slot_empty(void)
{
	put_frame(0, 0, 0, 4000000);
	struct stream *s = dry_port();
	g_plc = 0;
	for (int i = 0; i < 5; i++)
		tick(s);
	g_plc = 1;
	CHK(s->n_underrun == 5);
	CHK(g_sends == 0);
	CHK(s->emit_ctr == 100);
}

static void test_rate_change_mute(void)
{
	put_frame(1, 0, 0, 4000000);
	put_frame(2, 0xcd, 0xea, 4000000);
	struct stream *s = dry_port();
	g_mute_until = ns_now() + 60 * 1000000000LL;
	s->r_tail = 3;

	tick(s);                                   /* an audio frame */
	CHK(loudest() == 0);
	CHK(whole());

	tick(s);                                   /* a command, with its 12 samples */
	CHK(memcmp(g_out + 16, g_slots[2] + 16, REAC_AUDIO_OFFSET - 16) == 0);
	CHK(g_out[16] == 0xcd);
	CHK(whole());
	int heard = 0;
	for (int b = REAC_AUDIO_OFFSET; b < LEN - 2; b++)
		if (g_out[b]) heard++;
	CHK(heard == 0);

	s->last_idx = 1;                           /* and a gap in the mute */
	tick(s);
	CHK(loudest() == 0);
	CHK(whole());
	g_mute_until = 0;
}

int main(void)
{
	test_gap_fades_to_silence();
	test_control_frame_is_not_repeated();
	test_real_frame_ends_the_gap();
	test_no_plc_leaves_the_slot_empty();
	test_rate_change_mute();
	if (fails) { fprintf(stderr, "test_plc: %d failure(s)\n", fails); return 1; }
	printf("test_plc: ok\n");
	return 0;
}
