/*
 * This file is part of the QDMA userspace application
 * to enable the user to execute the QDMA functionality
 *
 * Copyright (c) 2018-2022,  Xilinx, Inc.
 * All rights reserved.
 *
 * This source code is licensed under BSD-style license (found in the
 * LICENSE file in the root directory of this source tree)
 */

#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 500
#include <assert.h>
#include <fcntl.h>
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>

#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "dma_xfer_utils.c"

#define DEVICE_NAME_DEFAULT "/dev/qdma01000-MM-0"
#define SIZE_DEFAULT (4096)
#define COUNT_DEFAULT (1)

/* Exit codes */
#define EXIT_PASS          0
#define EXIT_DATA_MISMATCH 1
#define EXIT_DMA_ERROR     2
#define EXIT_OPEN_ERROR    3
#define EXIT_ALLOC_ERROR   4

enum pattern_type {
	PATTERN_INCR,
	PATTERN_WALKING1,
	PATTERN_RANDOM,
	PATTERN_AA55,
	PATTERN_ZEROES
};

static struct option const long_opts[] = {
	{"device", required_argument, NULL, 'd'},
	{"address", required_argument, NULL, 'a'},
	{"size", required_argument, NULL, 's'},
	{"offset", required_argument, NULL, 'o'},
	{"count", required_argument, NULL, 'c'},
	{"pattern", required_argument, NULL, 'p'},
	{"queues", required_argument, NULL, 'q'},
	{"help", no_argument, NULL, 'h'},
	{"verbose", no_argument, NULL, 'v'},
	{0, 0, 0, 0}
};

static void usage(const char *name)
{
	int i = 0;

	fprintf(stdout, "%s\n\n", name);
	fprintf(stdout, "usage: %s [OPTIONS]\n\n", name);
	fprintf(stdout,
		"DMA loopback data integrity test: H2C write, C2H read, compare.\n\n");

	fprintf(stdout, "  -%c (--%s) device (defaults to %s)\n",
		long_opts[i].val, long_opts[i].name, DEVICE_NAME_DEFAULT);
	i++;
	fprintf(stdout, "  -%c (--%s) the start address on the AXI bus\n",
		long_opts[i].val, long_opts[i].name);
	i++;
	fprintf(stdout,
		"  -%c (--%s) size of a single transfer in bytes, default %d\n",
		long_opts[i].val, long_opts[i].name, SIZE_DEFAULT);
	i++;
	fprintf(stdout, "  -%c (--%s) page offset of transfer\n",
		long_opts[i].val, long_opts[i].name);
	i++;
	fprintf(stdout, "  -%c (--%s) number of iterations, default %d\n",
		long_opts[i].val, long_opts[i].name, COUNT_DEFAULT);
	i++;
	fprintf(stdout,
		"  -%c (--%s) data pattern: incr, walking1, random, aa55, zeroes (default: incr)\n",
		long_opts[i].val, long_opts[i].name);
	i++;
	fprintf(stdout, "  -%c (--%s) number of queues for multi-queue test (default: 1)\n",
		long_opts[i].val, long_opts[i].name);
	i++;
	fprintf(stdout, "  -%c (--%s) print usage help and exit\n",
		long_opts[i].val, long_opts[i].name);
	i++;
	fprintf(stdout, "  -%c (--%s) verbose output (hex dump on mismatch)\n",
		long_opts[i].val, long_opts[i].name);
}

static enum pattern_type parse_pattern(const char *name)
{
	if (strcmp(name, "incr") == 0)
		return PATTERN_INCR;
	if (strcmp(name, "walking1") == 0)
		return PATTERN_WALKING1;
	if (strcmp(name, "random") == 0)
		return PATTERN_RANDOM;
	if (strcmp(name, "aa55") == 0)
		return PATTERN_AA55;
	if (strcmp(name, "zeroes") == 0)
		return PATTERN_ZEROES;

	fprintf(stderr, "Unknown pattern '%s', using 'incr'\n", name);
	return PATTERN_INCR;
}

static const char *pattern_name(enum pattern_type p)
{
	switch (p) {
	case PATTERN_INCR:     return "incr";
	case PATTERN_WALKING1: return "walking1";
	case PATTERN_RANDOM:   return "random";
	case PATTERN_AA55:     return "aa55";
	case PATTERN_ZEROES:   return "zeroes";
	default:               return "unknown";
	}
}

static void fill_pattern(char *buffer, uint64_t size, enum pattern_type pat,
			  unsigned int seed)
{
	uint64_t i;

	switch (pat) {
	case PATTERN_INCR:
		for (i = 0; i < size; i++)
			buffer[i] = i & 0xFF;
		break;
	case PATTERN_WALKING1:
		for (i = 0; i < size; i++)
			buffer[i] = 1 << (i % 8);
		break;
	case PATTERN_RANDOM:
		srand(seed);
		for (i = 0; i < size; i++)
			buffer[i] = rand() & 0xFF;
		break;
	case PATTERN_AA55:
		for (i = 0; i < size; i++)
			buffer[i] = (i & 1) ? 0x55 : 0xAA;
		break;
	case PATTERN_ZEROES:
		memset(buffer, 0, size);
		break;
	}
}

static void dump_mismatch(const char *expected, const char *actual,
			   uint64_t size, uint64_t mismatch_offset)
{
	uint64_t start, end, i;

	/* Show 32 bytes around the mismatch, aligned to 16 */
	start = (mismatch_offset >= 16) ? (mismatch_offset - 16) & ~0xFULL : 0;
	end = mismatch_offset + 16;
	if (end > size)
		end = size;

	fprintf(stdout, "  Expected:");
	for (i = start; i < end; i++) {
		if ((i % 16) == 0)
			fprintf(stdout, "\n    0x%04lx: ", i);
		else if ((i % 8) == 0)
			fprintf(stdout, " ");
		fprintf(stdout, " %02x", (unsigned char)expected[i]);
	}
	fprintf(stdout, "\n  Actual:");
	for (i = start; i < end; i++) {
		if ((i % 16) == 0)
			fprintf(stdout, "\n    0x%04lx: ", i);
		else if ((i % 8) == 0)
			fprintf(stdout, " ");
		if (expected[i] != actual[i])
			fprintf(stdout, "*%02x", (unsigned char)actual[i]);
		else
			fprintf(stdout, " %02x", (unsigned char)actual[i]);
	}
	fprintf(stdout, "\n");
}

static int test_loopback(char *devname, uint64_t addr, uint64_t size,
			 uint64_t offset, uint64_t count,
			 enum pattern_type pat, unsigned int seed)
{
	uint64_t i;
	ssize_t rc;
	char *h2c_buf = NULL;
	char *c2h_buf = NULL;
	char *h2c_aligned = NULL;
	char *c2h_aligned = NULL;
	struct timespec ts_start, ts_end, ts_h2c_end;
	int fpga_fd;
	int pass_count = 0;
	int fail_count = 0;
	double h2c_time, c2h_time;

	fpga_fd = open(devname, O_RDWR);
	if (fpga_fd < 0) {
		fprintf(stderr, "unable to open device %s, %d.\n",
			devname, fpga_fd);
		perror("open device");
		return EXIT_OPEN_ERROR;
	}

	posix_memalign((void **)&h2c_aligned, 4096, size + 4096);
	if (!h2c_aligned) {
		fprintf(stderr, "OOM allocating H2C buffer %lu.\n",
			size + 4096);
		close(fpga_fd);
		return EXIT_ALLOC_ERROR;
	}

	posix_memalign((void **)&c2h_aligned, 4096, size + 4096);
	if (!c2h_aligned) {
		fprintf(stderr, "OOM allocating C2H buffer %lu.\n",
			size + 4096);
		free(h2c_aligned);
		close(fpga_fd);
		return EXIT_ALLOC_ERROR;
	}

	h2c_buf = h2c_aligned + offset;
	c2h_buf = c2h_aligned + offset;

	for (i = 0; i < count; i++) {
		/* Fill H2C buffer with pattern */
		fill_pattern(h2c_buf, size, pat, seed + i);

		/* Clear C2H buffer */
		memset(c2h_buf, 0, size);

		/* H2C: write to device */
		clock_gettime(CLOCK_MONOTONIC, &ts_start);

		rc = write_from_buffer(devname, fpga_fd, h2c_buf, size, addr);
		if (rc < 0) {
			fprintf(stdout,
				"[FAIL] Iteration %lu/%lu: H2C write failed (%zd)\n",
				i + 1, count, rc);
			fail_count++;
			continue;
		}

		clock_gettime(CLOCK_MONOTONIC, &ts_h2c_end);

		/* C2H: read from device */
		rc = read_to_buffer(devname, fpga_fd, c2h_buf, size, addr);
		if (rc < 0) {
			fprintf(stdout,
				"[FAIL] Iteration %lu/%lu: C2H read failed (%zd)\n",
				i + 1, count, rc);
			fail_count++;
			continue;
		}

		clock_gettime(CLOCK_MONOTONIC, &ts_end);

		/* Compute timing */
		ts_h2c_end.tv_sec -= ts_start.tv_sec;
		ts_h2c_end.tv_nsec -= ts_start.tv_nsec;
		if (ts_h2c_end.tv_nsec < 0) {
			ts_h2c_end.tv_sec--;
			ts_h2c_end.tv_nsec += 1000000000;
		}
		h2c_time = ts_h2c_end.tv_sec * 1000.0 +
			   ts_h2c_end.tv_nsec / 1000000.0;

		timespec_sub(&ts_end, &ts_start);
		c2h_time = ts_end.tv_sec * 1000.0 +
			   ts_end.tv_nsec / 1000000.0 - h2c_time;

		/* Compare buffers */
		if (memcmp(h2c_buf, c2h_buf, size) == 0) {
			fprintf(stdout,
				"[PASS] Iteration %lu/%lu: %lu bytes, H2C %.2fms, C2H %.2fms\n",
				i + 1, count, size, h2c_time, c2h_time);
			pass_count++;
		} else {
			/* Find first mismatch */
			uint64_t j;

			for (j = 0; j < size; j++) {
				if (h2c_buf[j] != c2h_buf[j])
					break;
			}
			fprintf(stdout,
				"[FAIL] Iteration %lu/%lu: mismatch at byte offset 0x%lx\n",
				i + 1, count, j);
			if (verbose)
				dump_mismatch(h2c_buf, c2h_buf, size, j);
			fail_count++;
		}
	}

	close(fpga_fd);
	free(h2c_aligned);
	free(c2h_aligned);

	if (count > 1) {
		fprintf(stdout, "\nResult: %d/%lu PASSED, %d/%lu FAILED\n",
			pass_count, count, fail_count, count);
	}

	return (fail_count > 0) ? EXIT_DATA_MISMATCH : EXIT_PASS;
}

int main(int argc, char *argv[])
{
	int cmd_opt;
	char *device = DEVICE_NAME_DEFAULT;
	uint64_t address = 0;
	uint64_t size = SIZE_DEFAULT;
	uint64_t offset = 0;
	uint64_t count = COUNT_DEFAULT;
	uint64_t num_queues = 1;
	enum pattern_type pattern = PATTERN_INCR;
	unsigned int seed;
	int rc, worst_rc = EXIT_PASS;
	uint64_t qi;

	seed = (unsigned int)time(NULL);

	while ((cmd_opt =
		getopt_long(argc, argv, "vhc:d:a:s:o:p:q:", long_opts,
			    NULL)) != -1) {
		switch (cmd_opt) {
		case 0:
			/* long option */
			break;
		case 'd':
			device = strdup(optarg);
			break;
		case 'a':
			address = getopt_integer(optarg);
			break;
		case 's':
			size = getopt_integer(optarg);
			break;
		case 'o':
			offset = getopt_integer(optarg) & 4095;
			break;
		case 'c':
			count = getopt_integer(optarg);
			break;
		case 'p':
			pattern = parse_pattern(optarg);
			break;
		case 'q':
			num_queues = getopt_integer(optarg);
			break;
		case 'v':
			verbose = 1;
			break;
		case 'h':
		default:
			usage(argv[0]);
			exit(0);
			break;
		}
	}

	fprintf(stdout, "=== QDMA DMA Loopback Data Integrity Test ===\n");
	fprintf(stdout, "Device:  %s\n", device);
	fprintf(stdout, "Size:    %lu bytes\n", size);
	fprintf(stdout, "Count:   %lu iterations\n", count);
	fprintf(stdout, "Pattern: %s\n", pattern_name(pattern));
	if (address)
		fprintf(stdout, "Address: 0x%lx\n", address);
	if (num_queues > 1)
		fprintf(stdout, "Queues:  %lu\n", num_queues);
	fprintf(stdout, "\n");

	if (num_queues <= 1) {
		/* Single queue mode */
		rc = test_loopback(device, address, size, offset, count,
				   pattern, seed);
		worst_rc = rc;
	} else {
		/* Multi-queue mode: strip trailing -<QID> if present */
		char dev_prefix[256];
		char *last_dash;
		int q_pass = 0, q_fail = 0;

		strncpy(dev_prefix, device, sizeof(dev_prefix) - 1);
		dev_prefix[sizeof(dev_prefix) - 1] = '\0';

		/* Strip trailing -<number> to get the prefix */
		last_dash = strrchr(dev_prefix, '-');
		if (last_dash) {
			char *endp;

			strtoul(last_dash + 1, &endp, 10);
			if (*endp == '\0')
				*last_dash = '\0';
		}

		for (qi = 0; qi < num_queues; qi++) {
			char dev_node[512];

			snprintf(dev_node, sizeof(dev_node), "%s-%lu",
				 dev_prefix, qi);
			fprintf(stdout, "--- Queue %lu: %s ---\n", qi,
				dev_node);

			rc = test_loopback(dev_node, address, size, offset,
					   count, pattern, seed);
			if (rc == EXIT_PASS)
				q_pass++;
			else
				q_fail++;
			if (rc > worst_rc)
				worst_rc = rc;
			fprintf(stdout, "\n");
		}

		fprintf(stdout, "=== Multi-Queue Summary: %d/%lu queues PASSED, %d/%lu FAILED ===\n",
			q_pass, num_queues, q_fail, num_queues);
	}

	fprintf(stdout, "Exit code: %d\n", worst_rc);
	return worst_rc;
}
