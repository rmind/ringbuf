/*
 * Copyright (c) 2017 Mindaugas Rasiukevicius <rmind at netbsd org>
 * All rights reserved.
 *
 * Use is subject to license terms, as specified in the LICENSE file.
 */

#include <stdio.h>
#include <stdlib.h>
#include <assert.h>

#include "ringbuf.h"

#define	MAX_WORKERS	2

static size_t		ringbuf_obj_size;

static void
test_wraparound(void)
{
	const size_t n = 1000;
	ringbuf_t *r = malloc(ringbuf_obj_size);
	ringbuf_worker_t *w;
	size_t len, woff;
	ssize_t off;

	/* Size n, but only (n - 1) can be produced at a time. */
	ringbuf_setup(r, MAX_WORKERS, n);
	w = ringbuf_register(r, 0);

	/* Produce (n / 2 + 1) and then attempt another (n / 2 - 1). */
	off = ringbuf_acquire(r, w, n / 2 + 1);
	assert(off == 0);
	ringbuf_produce(r, w);

	off = ringbuf_acquire(r, w, n / 2 - 1);
	assert(off == -1);

	/* Consume (n / 2 + 1) bytes. */
	len = ringbuf_consume(r, &woff);
	assert(len == (n / 2 + 1) && woff == 0);
	ringbuf_release(r, len);

	/* All consumed, attempt (n / 2 + 1) now. */
	off = ringbuf_acquire(r, w, n / 2 + 1);
	assert(off == -1);

	/* However, wraparound can be successful with (n / 2). */
	off = ringbuf_acquire(r, w, n / 2);
	assert(off == 0);
	ringbuf_produce(r, w);

	/* Consume (n / 2) bytes. */
	len = ringbuf_consume(r, &woff);
	assert(len == (n / 2) && woff == 0);
	ringbuf_release(r, len);

	ringbuf_unregister(r, w);
	free(r);
}

static void
test_multi(void)
{
	ringbuf_t *r = malloc(ringbuf_obj_size);
	ringbuf_worker_t *w;
	size_t len, woff;
	ssize_t off;

	ringbuf_setup(r, MAX_WORKERS, 3);
	w = ringbuf_register(r, 0);

	/*
	 * Produce 2 bytes.
	 */

	off = ringbuf_acquire(r, w, 1);
	assert(off == 0);
	ringbuf_produce(r, w);

	off = ringbuf_acquire(r, w, 1);
	assert(off == 1);
	ringbuf_produce(r, w);

	off = ringbuf_acquire(r, w, 1);
	assert(off == -1);

	/*
	 * Consume 2 bytes.
	 */
	len = ringbuf_consume(r, &woff);
	assert(len == 2 && woff == 0);
	ringbuf_release(r, len);

	len = ringbuf_consume(r, &woff);
	assert(len == 0);

	/*
	 * Produce another 2 with wrap-around.
	 */

	off = ringbuf_acquire(r, w, 2);
	assert(off == -1);

	off = ringbuf_acquire(r, w, 1);
	assert(off == 2);
	ringbuf_produce(r, w);

	off = ringbuf_acquire(r, w, 1);
	assert(off == 0);
	ringbuf_produce(r, w);

	off = ringbuf_acquire(r, w, 1);
	assert(off == -1);

	/*
	 * Consume 1 byte at the end and 1 byte at the beginning.
	 */

	len = ringbuf_consume(r, &woff);
	assert(len == 1 && woff == 2);
	ringbuf_release(r, len);

	len = ringbuf_consume(r, &woff);
	assert(len == 1 && woff == 0);
	ringbuf_release(r, len);

	ringbuf_unregister(r, w);
	free(r);
}

static void
test_overlap(void)
{
	ringbuf_t *r = malloc(ringbuf_obj_size);
	ringbuf_worker_t *w1, *w2;
	size_t len, woff;
	ssize_t off;

	ringbuf_setup(r, MAX_WORKERS, 10);
	w1 = ringbuf_register(r, 0);
	w2 = ringbuf_register(r, 1);

	/*
	 * Producer 1: acquire 5 bytes.  Consumer should fail.
	 */
	off = ringbuf_acquire(r, w1, 5);
	assert(off == 0);

	len = ringbuf_consume(r, &woff);
	assert(len == 0);

	/*
	 * Producer 2: acquire 3 bytes.  Consumer should still fail.
	 */
	off = ringbuf_acquire(r, w2, 3);
	assert(off == 5);

	len = ringbuf_consume(r, &woff);
	assert(len == 0);

	/*
	 * Producer 1: commit.  Consumer can get the first range.
	 */
	ringbuf_produce(r, w1);
	len = ringbuf_consume(r, &woff);
	assert(len == 5 && woff == 0);
	ringbuf_release(r, len);

	len = ringbuf_consume(r, &woff);
	assert(len == 0);

	/*
	 * Producer 1: acquire-produce 4 bytes, triggering wrap-around.
	 * Consumer should still fail.
	 */
	off = ringbuf_acquire(r, w1, 4);
	assert(off == 0);

	len = ringbuf_consume(r, &woff);
	assert(len == 0);

	ringbuf_produce(r, w1);
	len = ringbuf_consume(r, &woff);
	assert(len == 0);

	/*
	 * Finally, producer 2 commits its 3 bytes.
	 * Consumer can proceed for both ranges.
	 */
	ringbuf_produce(r, w2);
	len = ringbuf_consume(r, &woff);
	assert(len == 3 && woff == 5);
	ringbuf_release(r, len);

	len = ringbuf_consume(r, &woff);
	assert(len == 4 && woff == 0);
	ringbuf_release(r, len);

	ringbuf_unregister(r, w1);
	ringbuf_unregister(r, w2);
	free(r);
}

static void
test_random(void)
{
	ringbuf_t *r = malloc(ringbuf_obj_size);
	ringbuf_worker_t *w1, *w2;
	ssize_t off1 = -1, off2 = -1;
	unsigned n = 1000 * 1000 * 50;
	unsigned char buf[500];

	ringbuf_setup(r, MAX_WORKERS, sizeof(buf));
	w1 = ringbuf_register(r, 0);
	w2 = ringbuf_register(r, 1);

	while (n--) {
		size_t len, woff;

		len = random() % (sizeof(buf) / 2) + 1;
		switch (random() % 3) {
		case 0:	// consumer
			len = ringbuf_consume(r, &woff);
			if (len > 0) {
				size_t vlen = 0;
				assert(woff < sizeof(buf));
				while (vlen < len) {
					size_t mlen = (unsigned)buf[woff];
					assert(mlen > 0);
					vlen += mlen;
					woff += mlen;
				}
				assert(vlen == len);
				ringbuf_release(r, len);
			}
			break;
		case 1:	// producer 1
			if (off1 == -1) {
				if ((off1 = ringbuf_acquire(r, w1, len)) >= 0) {
					assert((size_t)off1 < sizeof(buf));
					buf[off1] = len - 1;
				}
			} else {
				buf[off1]++;
				ringbuf_produce(r, w1);
				off1 = -1;
			}
			break;
		case 2:	// producer 2
			if (off2 == -1) {
				if ((off2 = ringbuf_acquire(r, w2, len)) >= 0) {
					assert((size_t)off2 < sizeof(buf));
					buf[off2] = len - 1;
				}
			} else {
				buf[off2]++;
				ringbuf_produce(r, w2);
				off2 = -1;
			}
			break;
		}
	}
	ringbuf_unregister(r, w1);
	ringbuf_unregister(r, w2);
	free(r);
}

static void
test_worker_scan_boundaries(void)
{
	/* Cover quad multiples, tails (1..9), unregistered gaps, and early exit. */
	const unsigned counts[] = { 1, 3, 4, 5, 7, 8, 9 };

	for (size_t ci = 0; ci < sizeof(counts) / sizeof(counts[0]); ci++) {
		const unsigned nw = counts[ci];
		size_t sz = 0;
		ringbuf_t *r;
		ringbuf_worker_t *ws[9];
		size_t len, woff;
		ssize_t off;

		ringbuf_get_sizes(nw, &sz, NULL);
		r = malloc(sz);
		assert(r != NULL);
		ringbuf_setup(r, nw, 128);

		/* Register only the last slot first; unregistered slots must be inert. */
		ws[nw - 1] = ringbuf_register(r, nw - 1);
		assert(ws[nw - 1] != NULL);
		off = ringbuf_acquire(r, ws[nw - 1], 24);
		assert(off == 0);
		len = ringbuf_consume(r, &woff);
		assert(len == 0);
		ringbuf_produce(r, ws[nw - 1]);
		len = ringbuf_consume(r, &woff);
		assert(len == 24 && woff == 0);
		ringbuf_release(r, len);

		/* Register remaining slots and test blocker at every position. */
		for (unsigned i = 0; i + 1 < nw; i++) {
			ws[i] = ringbuf_register(r, i);
			assert(ws[i] != NULL);
		}
		for (unsigned b = 0; b < nw; b++) {
			unsigned other = (b + 1) % nw;
			ssize_t o1, o2;

			o1 = ringbuf_acquire(r, ws[b], 16);
			assert(o1 >= 0);
			if (nw > 1) {
				o2 = ringbuf_acquire(r, ws[other], 16);
				assert(o2 >= 0);
				ringbuf_produce(r, ws[other]);
				/* Blocker at written must yield 0 even with later ready data. */
				len = ringbuf_consume(r, &woff);
				assert(len == 0);
			}
			ringbuf_produce(r, ws[b]);
			len = ringbuf_consume(r, &woff);
			assert(len > 0);
			ringbuf_release(r, len);
			/* Drain if wrapped across two contiguous segments. */
			len = ringbuf_consume(r, &woff);
			if (len > 0) {
				ringbuf_release(r, len);
			}
			assert(ringbuf_consume(r, &woff) == 0);
		}

		/*
		 * Test small non-zero ready delta (1 and 16 bytes ahead of written)
		 * inside a quad so early exit triggers only at min_delta == 0.
		 */
		if (nw >= 4) {
			ssize_t p0, p1;

			p0 = ringbuf_acquire(r, ws[0], 1);
			assert(p0 >= 0);
			p1 = ringbuf_acquire(r, ws[1], 16);
			assert(p1 >= 0);
			ringbuf_produce(r, ws[0]);
			len = ringbuf_consume(r, &woff);
			assert(len == 1 && woff == (size_t)p0);
			ringbuf_release(r, len);
			ringbuf_produce(r, ws[1]);
			len = ringbuf_consume(r, &woff);
			assert(len == 16 && woff == (size_t)p1);
			ringbuf_release(r, len);
		}

		/*
		 * Test full-buffer rejection (deferred seen_off store),
		 * wrap-around with an in-flight wrapped producer, and unregister.
		 */
		if (nw >= 4) {
			ssize_t a0, a1, a2, af;

			/* Advance written to 80, next to 80. */
			for (;;) {
				a0 = ringbuf_acquire(r, ws[0], 16);
				assert(a0 >= 0);
				ringbuf_produce(r, ws[0]);
				len = ringbuf_consume(r, &woff);
				assert(len == 16);
				ringbuf_release(r, len);
				if (woff == 64) {
					break;
				}
			}
			/* Produce 20 bytes at 80..100, then wrap ws[1] to 0..40 (end=100). */
			a0 = ringbuf_acquire(r, ws[0], 20);
			assert(a0 == 80);
			ringbuf_produce(r, ws[0]);

			a1 = ringbuf_acquire(r, ws[1], 40);
			assert(a1 == 0);
			/* While ws[1] holds seen_off=100 (end), consumer gets 80..100 only. */
			len = ringbuf_consume(r, &woff);
			assert(len == 20 && woff == 80);
			ringbuf_release(r, len);
			/* Now written == end == 100, ws[1] still holds seen_off == 100 -> 0! */
			len = ringbuf_consume(r, &woff);
			assert(len == 0);
			/* Full-buffer acquire must fail cleanly without stalling consume. */
			af = ringbuf_acquire(r, ws[2], 60);
			assert(af == -1);
			/* ws[2] acquires after wrap at offset 40 (< written=100). */
			a2 = ringbuf_acquire(r, ws[2], 20);
			assert(a2 == 40);
			ringbuf_produce(r, ws[1]);
			/* Wrap completes; consumer gets ws[1]'s 40 bytes at 0, blocked at 40. */
			len = ringbuf_consume(r, &woff);
			assert(len == 40 && woff == 0);
			ringbuf_release(r, len);
			assert(ringbuf_consume(r, &woff) == 0);
			ringbuf_produce(r, ws[2]);
			len = ringbuf_consume(r, &woff);
			assert(len == 20 && woff == 40);
			ringbuf_release(r, len);
		}

		for (unsigned i = 0; i < nw; i++) {
			ringbuf_unregister(r, ws[i]);
		}
		free(r);
	}
}

int
main(void)
{
	ringbuf_get_sizes(MAX_WORKERS, &ringbuf_obj_size, NULL);
	test_wraparound();
	test_multi();
	test_overlap();
	test_worker_scan_boundaries();
	test_random();
	puts("ok");
	return 0;
}
