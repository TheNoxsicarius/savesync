#ifndef SSLOG_H
#define SSLOG_H
#include <stdint.h>

#define SS_LOG_PATH "sdmc:/switch/savesync/sysmodule.log"

/* Seconds since the module started (from the system tick; no wall clock needed). */
uint32_t sslog_uptime_s(void);
/* Appends "[  123s] message" to the log, rotating at ~200 KB. Safe to call often. */
void sslog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
