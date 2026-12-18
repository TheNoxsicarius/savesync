#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

#define LOG_MAX_BYTES (200 * 1024)

uint32_t sslog_uptime_s(void) {
    return (uint32_t)(armTicksToNs(armGetSystemTick()) / 1000000000ULL);
}

void sslog(const char *fmt, ...) {
    char line[320];
    va_list ap;
    FILE *f;
    long size;

    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);

    mkdir("sdmc:/switch", 0777);          /* harmless if they already exist */
    mkdir("sdmc:/switch/savesync", 0777);
    f = fopen(SS_LOG_PATH, "ab");
    if (!f) return;
    fprintf(f, "[%6us] %s\n", (unsigned)sslog_uptime_s(), line);
    size = ftell(f);
    fclose(f);
    if (size > LOG_MAX_BYTES) {           /* keep one previous log, drop the older one */
        unlink(SS_LOG_PATH ".old");
        rename(SS_LOG_PATH, SS_LOG_PATH ".old");
    }
}
