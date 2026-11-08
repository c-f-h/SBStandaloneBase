#ifndef SB_SERVICE_LOG_H
#define SB_SERVICE_LOG_H

/* Best-effort logging: no waiting for the system log or other callers. */
void sb_service_log_init(const char *tag, const char *socket_path);
void sb_service_log(const char *format, ...);

#endif
