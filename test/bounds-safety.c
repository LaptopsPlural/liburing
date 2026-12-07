/* SPDX-License-Identifier: MIT */
/*
 * Description: check that liburing.h compiles and works when included from
 *		-fbounds-safety code. This test is built twice, once as is and
 *		once through bounds-safety-annotated.c, which also defines
 *		LIBURING_ENABLE_BOUNDS_SAFETY_ANNOTATIONS.
 *
 *		Skipped if the compiler doesn't support -fbounds-safety. No
 *		kernel support is needed, the inline helpers are run against
 *		a ring that only lives in memory.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "helpers.h"

#if !defined(__has_feature)
#define HAVE_BOUNDS_SAFETY	0
#elif __has_feature(bounds_safety)
#define HAVE_BOUNDS_SAFETY	1
#else
#define HAVE_BOUNDS_SAFETY	0
#endif

#if !HAVE_BOUNDS_SAFETY

int main(void)
{
	return T_EXIT_SKIP;
}

#else /* #if !HAVE_BOUNDS_SAFETY */

#define NR_ENTRIES	4

/*
 * Locals that have their address passed to the helpers (io_uring_peek_cqe()
 * and friends) must be single pointers, or the compiler can't convert them.
 */
#define SINGLE	__attribute__((__single__))

static int test_sq_cq(void)
{
	struct io_uring_sqe sqes[NR_ENTRIES] = { };
	struct io_uring_cqe cqes[NR_ENTRIES] = { };
	unsigned sq_head = 0, sq_tail = 0, sq_flags = 0;
	unsigned cq_head = 0, cq_tail = 0;
	struct io_uring_cqe_iter iter;
	struct io_uring_cqe *SINGLE cqe;
	struct io_uring_sqe *sqe;
	char data;
	unsigned head, seen;
	struct io_uring ring = { };
	int ret;

	ring.sq.khead = &sq_head;
	ring.sq.ktail = &sq_tail;
	ring.sq.kflags = &sq_flags;
	ring.sq.sqes = sqes;
	ring.sq.ring_mask = NR_ENTRIES - 1;
	ring.sq.ring_entries = NR_ENTRIES;
	ring.cq.khead = &cq_head;
	ring.cq.ktail = &cq_tail;
	ring.cq.cqes = cqes;
	ring.cq.ring_mask = NR_ENTRIES - 1;
	ring.cq.ring_entries = NR_ENTRIES;
	ring.ring_fd = -1;

	/* fill the SQ, one more get must fail */
	for (int i = 0; i < NR_ENTRIES; i++) {
		sqe = io_uring_get_sqe(&ring);
		if (!sqe) {
			fprintf(stderr, "get_sqe failed at %d\n", i);
			return T_EXIT_FAIL;
		}
		io_uring_prep_nop(sqe);
		io_uring_sqe_set_data(sqe, &data);
	}
	if (io_uring_get_sqe(&ring)) {
		fprintf(stderr, "get_sqe returned entry on full SQ\n");
		return T_EXIT_FAIL;
	}
	if (sqes[NR_ENTRIES - 1].opcode != IORING_OP_NOP ||
	    sqes[NR_ENTRIES - 1].user_data != (unsigned long) &data) {
		fprintf(stderr, "sqe not prepared\n");
		return T_EXIT_FAIL;
	}

	/* empty CQ */
	ret = io_uring_peek_cqe(&ring, &cqe);
	if (ret != -EAGAIN) {
		fprintf(stderr, "peek on empty CQ: %d\n", ret);
		return T_EXIT_FAIL;
	}

	/* post two CQEs, as the kernel would */
	cqes[0].user_data = (unsigned long) &data;
	cqes[1].user_data = (unsigned long) &data;
	cq_tail = 2;

	ret = io_uring_peek_cqe(&ring, &cqe);
	if (ret || cqe != &cqes[0] || io_uring_cqe_get_data(cqe) != &data) {
		fprintf(stderr, "peek cqe: %d\n", ret);
		return T_EXIT_FAIL;
	}
	io_uring_cqe_seen(&ring, cqe);

	seen = 0;
	io_uring_for_each_cqe(&ring, head, cqe)
		seen++;
	if (seen != 1) {
		fprintf(stderr, "for_each_cqe saw %u\n", seen);
		return T_EXIT_FAIL;
	}

	iter = io_uring_cqe_iter_init(&ring);
	seen = 0;
	while (io_uring_cqe_iter_next(&iter, &cqe))
		seen++;
	if (seen != 1) {
		fprintf(stderr, "cqe iter saw %u\n", seen);
		return T_EXIT_FAIL;
	}
	io_uring_cq_advance(&ring, seen);
	if (cq_head != 2) {
		fprintf(stderr, "bad CQ head %u\n", cq_head);
		return T_EXIT_FAIL;
	}

	return T_EXIT_PASS;
}

/*
 * Prep helpers that take an array and a count, and the library calls that
 * carry the annotations. The ring has no fd, so the register calls just
 * fail with -EBADF, but they must get past the bounds checks, including
 * NULL for a sparse table, which is valid for the _tags variants.
 */
static int test_arrays(void)
{
	struct io_uring_sqe sqe = { };
	struct iovec iovecs[2] = { };
	char buf[16];
	int files[2] = { -1, -1 };
	__u64 tags[2] = { };
	struct io_uring ring = { };
	int ret;

	ring.ring_fd = -1;

	iovecs[0].iov_base = buf;
	iovecs[0].iov_len = sizeof(buf);
	iovecs[1].iov_base = buf;
	iovecs[1].iov_len = sizeof(buf);

	io_uring_prep_readv(&sqe, 0, iovecs, 2, 0);
	io_uring_prep_writev(&sqe, 0, iovecs, 2, 0);
	io_uring_prep_readv(&sqe, 0, NULL, 0, 0);

	ret = io_uring_register_files(&ring, files, 2);
	if (ret != -EBADF) {
		fprintf(stderr, "register_files: %d\n", ret);
		return T_EXIT_FAIL;
	}
	ret = io_uring_register_files_tags(&ring, files, tags, 2);
	if (ret != -EBADF) {
		fprintf(stderr, "register_files_tags: %d\n", ret);
		return T_EXIT_FAIL;
	}
	ret = io_uring_register_files_tags(&ring, NULL, NULL, 2);
	if (ret != -EBADF) {
		fprintf(stderr, "register_files_tags NULL: %d\n", ret);
		return T_EXIT_FAIL;
	}
	ret = io_uring_register_buffers_tags(&ring, NULL, NULL, 2);
	if (ret != -EBADF) {
		fprintf(stderr, "register_buffers_tags NULL: %d\n", ret);
		return T_EXIT_FAIL;
	}

	return T_EXIT_PASS;
}

static int test_recvmsg_out(void)
{
	struct io_uring_recvmsg_out *o;
	struct msghdr msgh = { };
	struct io_uring_probe *probe;
	struct io_uring_probe_op *ops;
	char buf[256] = { };
	void *SINGLE p;

	msgh.msg_namelen = 16;
	msgh.msg_controllen = 32;

	o = io_uring_recvmsg_validate(buf, sizeof(buf), &msgh);
	if (!o) {
		fprintf(stderr, "recvmsg validate failed\n");
		return T_EXIT_FAIL;
	}
	p = io_uring_recvmsg_name(o);
	if (p != buf + sizeof(*o)) {
		fprintf(stderr, "bad recvmsg name\n");
		return T_EXIT_FAIL;
	}
	p = io_uring_recvmsg_payload(o, &msgh);
	if (p != buf + sizeof(*o) + 16 + 32) {
		fprintf(stderr, "bad recvmsg payload\n");
		return T_EXIT_FAIL;
	}
	/* controllen is 0 in the zeroed buffer, so no cmsg */
	if (io_uring_recvmsg_cmsg_firsthdr(o, &msgh)) {
		fprintf(stderr, "unexpected cmsg\n");
		return T_EXIT_FAIL;
	}

	probe = calloc(1, sizeof(*probe) + 2 * sizeof(struct io_uring_probe_op));
	if (!probe)
		return T_EXIT_FAIL;
	probe->last_op = 1;
	probe->ops_len = 2;
	/* ops[] is a flexible array, so the compiler can't index it */
	ops = __builtin_unsafe_forge_bidi_indexable(probe->ops,
						    2 * sizeof(*ops));
	ops[1].flags = IO_URING_OP_SUPPORTED;
	if (io_uring_opcode_supported(probe, 0) ||
	    !io_uring_opcode_supported(probe, 1)) {
		fprintf(stderr, "bad opcode_supported\n");
		free(probe);
		return T_EXIT_FAIL;
	}
	free(probe);

	return T_EXIT_PASS;
}

int main(void)
{
	int ret;

	ret = test_sq_cq();
	if (ret != T_EXIT_PASS) {
		fprintf(stderr, "test_sq_cq failed\n");
		return ret;
	}
	ret = test_arrays();
	if (ret != T_EXIT_PASS) {
		fprintf(stderr, "test_arrays failed\n");
		return ret;
	}
	ret = test_recvmsg_out();
	if (ret != T_EXIT_PASS) {
		fprintf(stderr, "test_recvmsg_out failed\n");
		return ret;
	}

	return T_EXIT_PASS;
}

#endif /* #if !HAVE_BOUNDS_SAFETY */
