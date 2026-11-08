#define _POSIX_C_SOURCE 200809L
#include "service_log.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifndef SB_LOG_RATE_PER_MINUTE
#define SB_LOG_RATE_PER_MINUTE 60
#endif

/* The logger is initialized before starting threads. The try-lock ensures a
 * slow or preempted caller cannot block the playback or network threads. */
static volatile int busy;
static unsigned long dropped;
static char service_tag[32];
static struct sockaddr_un destination;
static socklen_t destination_length;
static time_t window_start;
static unsigned window_count;
static int window_initialized;

void sb_service_log_init(const char *tag, const char *path)
{
	memset(&destination, 0, sizeof destination);
	destination.sun_family = AF_UNIX;
	if (!path) path = "/dev/log";
	if (strlen(path) >= sizeof destination.sun_path) return;
	strcpy(destination.sun_path, path);
	destination_length = sizeof destination;
	snprintf(service_tag, sizeof service_tag, "%s", tag ? tag : "standalonebase");
}

static int deliver(const char *message, size_t length)
{
	int fd;
	ssize_t n;
	if (!destination_length) return 0;
	/* SOCK_NONBLOCK in socket's type is unavailable on the Touch's 2.6.26. */
	fd = socket(AF_UNIX, SOCK_DGRAM, 0);
	if (fd < 0) return 0;
	if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
		close(fd);
		return 0;
	}
	n = sendto(fd, message, length, MSG_DONTWAIT,
	           (struct sockaddr *)&destination, destination_length);
	close(fd);
	return n == (ssize_t)length;
}

void sb_service_log(const char *format, ...)
{
	char record[768];
	struct timespec now;
	unsigned long lost;
	int prefix, n;
	va_list args;
	if (__sync_lock_test_and_set(&busy, 1)) {
		__sync_fetch_and_add(&dropped, 1);
		return;
	}
	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) now.tv_sec = 0;
	if (!window_initialized || now.tv_sec < window_start || now.tv_sec - window_start >= 60) {
		window_initialized = 1;
		window_start = now.tv_sec;
		window_count = 0;
	}
	if (window_count >= SB_LOG_RATE_PER_MINUTE) {
		__sync_fetch_and_add(&dropped, 1);
		goto out;
	}
	lost = __sync_lock_test_and_set(&dropped, 0);
	if (lost) {
		++window_count;
		n = snprintf(record, sizeof record, "<28>%s: dropped %lu log records", service_tag, lost);
		if (n < 0 || !deliver(record, (size_t)n))
			__sync_fetch_and_add(&dropped, lost);
	}
	if (window_count >= SB_LOG_RATE_PER_MINUTE) {
		__sync_fetch_and_add(&dropped, 1);
		goto out;
	}
	++window_count;
	prefix = snprintf(record, sizeof record, "<30>%s: ", service_tag);
	if (prefix < 0 || (size_t)prefix >= sizeof record) goto out;
	va_start(args, format);
	n = vsnprintf(record + prefix, sizeof record - (size_t)prefix, format, args);
	va_end(args);
	if (n < 0) goto out;
	if ((size_t)n >= sizeof record - (size_t)prefix) {
		memcpy(record + sizeof record - 4, "...", 3);
		n = (int)(sizeof record - (size_t)prefix - 1);
	}
	while (n > 0 && (record[prefix + n - 1] == '\n' || record[prefix + n - 1] == '\r')) --n;
	if (!deliver(record, (size_t)prefix + (size_t)n))
		__sync_fetch_and_add(&dropped, 1);
out:
	__sync_lock_release(&busy);
}
