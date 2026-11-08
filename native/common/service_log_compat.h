#ifndef SB_SERVICE_LOG_COMPAT_H
#define SB_SERVICE_LOG_COMPAT_H

#include <stdio.h>
#ifdef SB_SERVICE_LOG_ENABLED
#include "service_log.h"
extern int sb_service_syslog_enabled;
#define SB_DIAG(...) do { \
	if (sb_service_syslog_enabled) sb_service_log(__VA_ARGS__); \
	else fprintf(stderr, __VA_ARGS__); \
} while (0)
#else
#define SB_DIAG(...) fprintf(stderr, __VA_ARGS__)
#endif

#endif
