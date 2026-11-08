#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "../../native/common/http_trace.h"

int sb_service_syslog_enabled = 1;
static time_t tick = 1;
int __wrap_clock_gettime(clockid_t clock, struct timespec *now)
{
    (void)clock;
    now->tv_sec = tick;
    now->tv_nsec = 0;
    return 0;
}

static unsigned drain(int fd)
{
    unsigned count = 0;
    char record[1024];
    ssize_t n;
    while ((n = recv(fd, record, sizeof record, 0)) >= 0) {
        assert(n <= 767);
        ++count;
    }
    assert(errno == EAGAIN || errno == EWOULDBLOCK);
    return count;
}

int main(void)
{
    char directory[] = "/tmp/sb-trace-budget.XXXXXX";
    assert(mkdtemp(directory));
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof address.sun_path, "%s/log", directory);
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(fd >= 0);
    assert(bind(fd, (struct sockaddr *)&address, sizeof address) == 0);
    assert(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
    sb_service_log_init("trace-test", address.sun_path);
    unsetenv("SB_HTTP_TRACE");
    sb_trace_log("disabled");
    assert(drain(fd) == 0);
    setenv("SB_HTTP_TRACE", "1", 1);
    unsigned count = 0;
    for (unsigned i = 0; i < 100; ++i) {
        if (i % 2) sb_trace_log("event=test index=%u", i);
        else sb_service_log("application diagnostic %u", i);
        count += drain(fd);
    }
    assert(count == 60); /* Traces and application diagnostics share a budget. */
    tick = 60;
    sb_trace_log("still within first full 60-second window");
    assert(drain(fd) == 0);
    tick = 61;
    count = 0;
    for (unsigned i = 0; i < 100; ++i) {
        sb_trace_log("event=next_window index=%u", i);
        count += drain(fd);
    }
    assert(count == 60); /* Includes the suppressed-record summary. */
    close(fd);
    unlink(address.sun_path);
    rmdir(directory);
    return 0;
}
