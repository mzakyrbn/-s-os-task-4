#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <limits.h>
#include <fcntl.h>
#include <stdint.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <inttypes.h>
#include <errno.h>
#include <sys/types.h>
#include "iolib.h"
#include "banner.h"

int main(int argc, char* argv[]) {
	char *dir = NULL;
	char *mode = NULL;
	char *dev = NULL;

	int size = 0;
	int bs = 0;
	bool isFsync = false;

	bool dir_seen = false;
	bool size_seen = false;
	bool bs_seen = false;
	bool mode_seen = false;
	bool dev_seen = false;
	bool fsync_seen = false;

	for (int i = 1; i < argc; i++) {

		if (strcmp(argv[i], "--dir") == 0) {
			if (dir_seen) {
				fprintf(stderr, "Error: --dir was specified more than once.\n");
				return 1;
			}

			if (i + 1 >= argc) {
				fprintf(stderr, "Error: --dir requires a directory path.\n");
				return 1;
			}

			dir = argv[++i];
			dir_seen = true;
		}

		else if (strcmp(argv[i], "--size") == 0) {
			if (size_seen) {
				fprintf(stderr, "Error: --size was specified more than once.\n");
				return 1;
			}

			if (i + 1 >= argc) {
				fprintf(stderr, "Error: --size requires a value.\n");
				return 1;
			}

			if (parse_positive_int(argv[++i], "--size", &size) != 0) {
				return 1;
			}

			size_seen = true;
		}

		else if (strcmp(argv[i], "--bs") == 0) {
			if (bs_seen) {
				fprintf(stderr, "Error: --bs was specified more than once.\n");
				return 1;
			}

			if (i + 1 >= argc) {
				fprintf(stderr, "Error: --bs requires a value.\n");
				return 1;
			}

			if (parse_positive_int(argv[++i], "--bs", &bs) != 0) {
				return 1;
			}

			bs_seen = true;
		}

		else if (strcmp(argv[i], "--mode") == 0) {
			if (mode_seen) {
				fprintf(stderr, "Error: --mode was specified more than once.\n");
				return 1;
			}

			if (i + 1 >= argc) {
				fprintf(stderr, "Error: --mode requires a value.\n");
				return 1;
			}

			mode = argv[++i];
			mode_seen = true;
		}

		else if (strcmp(argv[i], "--dev") == 0) {
			if (dev_seen) {
				fprintf(stderr, "Error: --dev was specified more than once.\n");
				return 1;
			}

			if (i + 1 >= argc) {
				fprintf(stderr, "Error: --dev requires a device name.\n");
				return 1;
			}

			dev = argv[++i];
			dev_seen = true;
		}

		else if (strcmp(argv[i], "--fsync") == 0) {
			if (fsync_seen) {
				fprintf(stderr, "Error: --fsync was specified more than once.\n");
				return 1;
			}

			isFsync = true;
			fsync_seen = true;
		}

		else {
			fprintf(stderr, "Error: Unknown argument '%s'.\n", argv[i]);
			return 1;
		}
	}

if (!dir_seen || !size_seen || !bs_seen || !mode_seen || !dev_seen) {
    fprintf(stderr, "Usage: %s --dir DIR --size MB --bs KB --mode MODE --dev DEVICE [--fsync]\n", argv[0]);
    return 1;
}

	if (!valid_mode(mode)) {
		fprintf(stderr, "Error: Invalid mode '%s'.\n" "Allowed modes: seqwrite, randwrite, seqread, randread.\n", mode);
		return 1;
	}

	if (!valid_directory(dir)) {
		fprintf(stderr, "Error: '%s' is not a valid directory.\n", dir);
		return 1;
	}

	if (access(dir, W_OK) != 0) {
		perror("Directory is not writable");
		return 1;
	}

	if (!valid_device(dev)) {
		fprintf(stderr, "Error: Device '%s' does not exist under /sys/block.\n", dev);
		return 1;
	}

	if (isFsync && strcmp(mode, "seqwrite") != 0 && strcmp(mode, "randwrite") != 0) {
		fprintf(stderr, "Error: --fsync can only be used with seqwrite or randwrite.\n");
		return 1;
	}

	uint64_t total_size_bytes = (uint64_t)size * 1024 * 1024;
	uint64_t block_size_bytes = (uint64_t)bs * 1024;

	if (block_size_bytes > total_size_bytes) {
		fprintf(stderr,
			"Error: Block size cannot be larger than workload size.\n");
		return 1;
	}

	if (total_size_bytes % block_size_bytes != 0) {
		fprintf(stderr,
			"Error: Workload size must be divisible by block size.\n");
		return 1;
	}

	uint64_t operation_count = total_size_bytes / block_size_bytes;

	if (operation_count == 0 || operation_count > SIZE_MAX) {
		fprintf(stderr, "Error: Invalid number of I/O operations.\n");
		return 1;
	}

	if (operation_count > SIZE_MAX / sizeof(uint64_t)) {
		fprintf(stderr, "Error: Latency array size is too large.\n");
		return 1;
	}

	char filepath[PATH_MAX];
	
	snprintf(filepath, sizeof(filepath), "%s/testfile.dat", dir);

	char logsPath[PATH_MAX];

	if (io_write_environment_snapshot("06", logsPath, sizeof(logsPath)) != 0) {
		perror("environment snapshot");
	} else {
		printf("Environment snapshot saved: %s\n", logsPath);
	}

	size_t bsz = (size_t)bs * 1024;
	size_t n_ops = ((size_t)size * 1024) / (size_t)bs;
	uint64_t *lat = calloc(n_ops, sizeof(uint64_t));
	uint64_t total_bytes = 0;
	uint64_t elapsed_ns = 0;

	uint64_t dirty_before;
	uint64_t writeback_before;
	uint64_t dirty_after;
	uint64_t writeback_after;
	io_device_stats dev_before;
	io_device_stats dev_after;
	io_latency_stats lat_stats;
	char filename[128];

	int fd = -1;
	if (strcmp(mode, "seqwrite") == 0 || strcmp(mode, "randwrite") == 0) {
		fd = open(filepath, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	}

	if (strcmp(mode, "seqwrite") == 0) {
		io_read_memory_metrics(&dirty_before, &writeback_before);
		io_read_device_stats(dev, &dev_before, mode);

		char *buffer = malloc (bsz);
		memset(buffer, 0, bsz);
		uint64_t start = now_ns();

		for (size_t i = 0; i < n_ops; i++) {
			uint64_t before = now_ns();
			write(fd, buffer, bsz);
			total_bytes += bsz;
			uint64_t after = now_ns();
			lat[i] = after - before;
		}

		if (isFsync && fsync(fd) == -1) {
			perror("fsync");
		}
		elapsed_ns = now_ns() - start;

		io_read_memory_metrics(&dirty_after, &writeback_after);
		io_read_device_stats(dev, &dev_after, mode);

		log_latencies("seqwrite", lat, n_ops, bsz, filename, sizeof(filename));
		free(buffer);
		close(fd);
	}

	else if (strcmp(mode, "randwrite") == 0) {
		io_read_memory_metrics(&dirty_before, &writeback_before);
		io_read_device_stats(dev, &dev_before, mode);

		char *buffer = malloc (bsz);
		memset(buffer, 0, bsz);
		uint64_t start = now_ns();
		
		for (size_t i = 0; i < n_ops; i++) {
			size_t random_block = (size_t)rand() % n_ops;
			off_t offset = (off_t)random_block * (off_t)bsz;
			uint64_t before = now_ns();
			pwrite(fd, buffer, bsz, offset);
			total_bytes += bsz;
			uint64_t after = now_ns();
			lat[i] = after - before;
		}
		
		if (isFsync && fsync(fd) == -1) {
			perror("fsync");
		}
		elapsed_ns = now_ns() - start;

		io_read_memory_metrics(&dirty_after, &writeback_after);
		io_read_device_stats(dev, &dev_after, mode);

		log_latencies("randwrite", lat, n_ops, bsz, filename, sizeof(filename));
		free(buffer);
		close(fd);
	}


	// SEQREAD
	else if (strcmp(mode, "seqread") == 0) {
		if (ensure_file(filepath, (uint64_t)size * 1024 * 1024, bsz) != 0) {
			return 1;
		}

		fd = open(filepath, O_RDONLY);
		char *buf = malloc(bsz);
		if (fd < 0 || buf == NULL) {
			perror("seqread: open/malloc");
			return 1;
		}

		io_read_memory_metrics(&dirty_before, &writeback_before);
		io_read_device_stats(dev, &dev_before, mode);

		size_t done = 0;
		uint64_t start = now_ns();
		for (size_t i = 0; i < n_ops; i++) {
			uint64_t t0 = now_ns();
			ssize_t r = read(fd, buf, bsz);
			uint64_t t1 = now_ns();

			if (r < 0) {
				perror("seqread: read");
				break;
			}
			if (r == 0) {
				break; /* end of file */
			}
			lat[i] = t1 - t0;
			total_bytes += (uint64_t)r;
			done++;
		}
		elapsed_ns = now_ns() - start;
		n_ops = done;

		io_read_memory_metrics(&dirty_after, &writeback_after);
		io_read_device_stats(dev, &dev_after, mode);

		log_latencies("seqread", lat, n_ops, bsz, filename, sizeof(filename));
		free(buf);
		close(fd);
	}


	// RANDREAD
	else if (strcmp(mode, "randread") == 0) {
		if (ensure_file(filepath, (uint64_t)size * 1024 * 1024, bsz) != 0) {
			return 1;
		}

		fd = open(filepath, O_RDONLY);
		char *buf = malloc(bsz);
		if (fd < 0 || buf == NULL) {
			perror("randread: open/malloc");
			return 1;
		}

		srand((unsigned)time(NULL));

		io_read_memory_metrics(&dirty_before, &writeback_before);
		io_read_device_stats(dev, &dev_before, mode);

		size_t done = 0;
		uint64_t start = now_ns();
		for (size_t i = 0; i < n_ops; i++) {
			/* Random block index -> block-aligned offset inside the file. */
			off_t off = (off_t)((size_t)rand() % n_ops) * (off_t)bsz;

			uint64_t t0 = now_ns();
			ssize_t r = pread(fd, buf, bsz, off);
			uint64_t t1 = now_ns();

			if (r <= 0) {
				if (r < 0) {
					perror("randread: pread");
				}
				break;
			}
			lat[i] = t1 - t0;
			total_bytes += (uint64_t)r;
			done++;
		}
		elapsed_ns = now_ns() - start;
		n_ops = done;

		io_read_memory_metrics(&dirty_after, &writeback_after);
		io_read_device_stats(dev, &dev_after, mode);

		log_latencies("randread", lat, n_ops, bsz, filename, sizeof(filename));
		free(buf);
		close(fd);
	}
	else {
		printf("Mode is not valid. Please choose between 'seqwrite', 'randwrite', 'seqread', and 'randread'.");
	}

	io_compute_latency_stats(lat, n_ops, &lat_stats);
	double throughput = ((double)total_bytes / elapsed_ns) * 1e9 / (1024.0 * 1024.0);  
	uint64_t elapsed_s = elapsed_ns / 1e9;
	char dev_label[64];
	snprintf(dev_label, sizeof(dev_label), "%s stat", dev);
	char difference_label[128];
	snprintf(difference_label, sizeof(difference_label), "difference %s", dev);

	int64_t ios_delta = (int64_t)dev_after.ios - (int64_t)dev_before.ios;
	int64_t merges_delta = (int64_t)dev_after.merges - (int64_t)dev_before.merges;
	int64_t sectors_delta = (int64_t)dev_after.sectors - (int64_t)dev_before.sectors;
	char *action = (strstr(mode, "write") != NULL) ? "write" : "read";

	banner_call();
	printf(
		"\n[sebelum]\n%-16s: %" PRIu64 " kB\n%-16s: %" PRIu64 " kB\n%-16s: %s ios %" PRIu64 " | %s merges %" PRIu64 " | %s sectors %" PRIu64 "\n",
		"dirty", dirty_before, "Writeback", writeback_before, dev_label, action,
		dev_before.ios, action, dev_before.merges, action, dev_before.sectors  
	);
	printf(
		"\n[sesudah]\n%-16s: %" PRIu64 " kB\n%-16s: %" PRIu64 " kB\n%-16s: %s ios %" PRIu64 " | %s merges %" PRIu64 " | %s sectors %" PRIu64 "\n",
		"dirty", dirty_after, "Writeback", writeback_after, dev_label, action,
		dev_after.ios, action, dev_after.merges, action, dev_after.sectors  
	);
	printf(
		"difference %-16s: %s ios %+" PRId64 " | %s merges %+" PRId64 " | %s sectors %+" PRId64 "\n",
		difference_label, action, ios_delta, action, merges_delta, action, sectors_delta
	);
	printf(
		"\n%-16s: %" PRIu64 " s\n%-16s: %f MB/s\n%-16s: avg %f | min %" PRIu64 " | max %" PRIu64 " | p50 %" PRIu64 " | p95 %" PRIu64 " | p99 %" PRIu64 "\n%-16s: %s\n",
		"waktu eksekusi", elapsed_s, "Throughput", throughput, "Latensi (ns)", lat_stats.average_ns,
		lat_stats.min_ns, lat_stats.max_ns, lat_stats.p50_ns, lat_stats.p95_ns, lat_stats.p99_ns, "Log", filename
	);
}

