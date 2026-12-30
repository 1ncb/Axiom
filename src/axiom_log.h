// Axiom — shared console logging header (all spikes and later phases).
//
// Implements the project logging rules (HANDOFF.md, 2026-12-21):
//   1. Prints the exact FTP path of the log file at program start.
//   2. Writes every line to /data/axiom/logs/<name>.log, flushed after each
//      line (fflush + fsync).
//   3. Sends every line over UDP to the address in /data/axiom/log_target.txt
//      if that file exists (format: "a.b.c.d" or "a.b.c.d:port", default
//      port 9023). File missing or malformed = UDP off, never fatal.
//   4. Updates /data/axiom/logs/last_step.txt at every axiom_log_step() so a
//      crash location is visible even if nothing else survived.
//   5. Mirrors step updates and result lines to an on-screen callback
//      (axiom_log_set_screen) when a display path is available.
//   6. Ends the run with ONE compact block:
//        === AXIOM RESULT: <name> ===
//        PASS / FAIL / INCONCLUSIVE
//        <key values>
//        first error: <first line containing FAIL/FATAL/FAILED that was NOT
//                     logged through axiom_log_soft>
//        === END ===
//   7. Soft-caps the file log at AXIOM_LOG_MAX_LINES (default 300) lines;
//      the result block is always written regardless of the cap.
//   8. Writes ONLY under /data/axiom/ (S0 safety rule: no system files).
//
// Header-only, plain C (works from .c and .cpp). Only musl/POSIX APIs that
// the OpenOrbis SDK ships: stdio, unistd, sys/stat, BSD sockets, inet_addr
// (samples/networking shows plain BSD sockets on Orbis). All channels fail
// soft: a broken channel logs its errno once and never crashes the program.

#ifndef AXIOM_LOG_H
#define AXIOM_LOG_H

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef AXIOM_LOG_MAX_LINES
#define AXIOM_LOG_MAX_LINES 300
#endif

#define AXIOM_LOG_UDP_CHUNK 1024 /* keep datagrams under one MTU */

typedef void (*axiom_log_screen_fn)(const char *line);

static FILE *axlog_file = NULL;
static int axlog_sock = -1;
static struct sockaddr_in axlog_udp_addr;
static int axlog_udp_ready = 0;
static unsigned axlog_udp_sent = 0;
static unsigned axlog_udp_err = 0;
static unsigned axlog_lines = 0;
static unsigned axlog_dropped = 0; /* lines past the soft cap */
static char axlog_spike[64] = "";
static char axlog_first_error[512] = "";
static axiom_log_screen_fn axlog_screen = NULL;

/* The engine logs from its main thread, worker threads, and JNI callbacks.
 * Run-16 crashed inside musl fputc because those threads shared one unlocked
 * FILE* (the console libc does not provide working per-FILE stdio locks).
 * Serialize all mutation of the logger's state and all file/stdout/UDP writes
 * here. Screen callbacks are always invoked after unlocking so a callback can
 * log without deadlocking. The fatal signal handler does not use this header;
 * it writes with raw write(2) on its own O_APPEND descriptor. */
static pthread_mutex_t axlog_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Caller must hold axlog_mutex. */
static void axlog_udp_send_locked(const char *data, size_t len)
{
    if (!axlog_udp_ready || axlog_sock < 0) {
        return;
    }
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > AXIOM_LOG_UDP_CHUNK) {
            chunk = AXIOM_LOG_UDP_CHUNK;
        }
        ssize_t r = sendto(axlog_sock, data + off, chunk, 0,
                           (const struct sockaddr *)&axlog_udp_addr,
                           sizeof(axlog_udp_addr));
        if (r >= 0) {
            ++axlog_udp_sent;
        } else {
            ++axlog_udp_err;
        }
        off += chunk;
    }
}

/* One line out to stdout + file (flushed/fsynced) + UDP. No trailing newline
 * in fmt; the newline is added here. Caller must hold axlog_mutex. */
static void axlog_emit_locked(const char *line, int always_write)
{
    size_t len = strlen(line);

    fputs(line, stdout);
    fputc('\n', stdout);

    /* UDP first: even if the file dies later, the listener still gets lines. */
    axlog_udp_send_locked(line, len);

    if (axlog_file) {
        if (axlog_lines < AXIOM_LOG_MAX_LINES || always_write) {
            fputs(line, axlog_file);
            fputc('\n', axlog_file);
            fflush(axlog_file);
            fsync(fileno(axlog_file)); /* best effort; ignored on failure */
        } else {
            ++axlog_dropped;
        }
    }
    ++axlog_lines;
}

/* Reads /data/axiom/log_target.txt ("<ip>[:<port>]", default port 9023) and
 * opens the UDP socket. Returns 1 if UDP is armed. */
static int axlog_udp_init(void)
{
    FILE *f = fopen("/data/axiom/log_target.txt", "r");
    if (!f) {
        return 0;
    }
    char buf[128];
    buf[0] = '\0';
    if (!fgets(buf, sizeof(buf), f)) {
        fclose(f);
        return 0;
    }
    fclose(f);

    /* Trim whitespace/newline. */
    char *end = buf + strlen(buf);
    while (end > buf && (end[-1] == '\n' || end[-1] == '\r' ||
                         end[-1] == ' ' || end[-1] == '\t')) {
        *--end = '\0';
    }
    char *p = buf;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '\0') {
        return 0;
    }

    char ip[64];
    unsigned port = 9023;
    const char *colon = strchr(p, ':');
    size_t ip_len = colon ? (size_t)(colon - p) : strlen(p);
    if (ip_len >= sizeof(ip)) {
        return 0;
    }
    memcpy(ip, p, ip_len);
    ip[ip_len] = '\0';
    if (colon && colon[1] != '\0') {
        port = (unsigned)atoi(colon + 1);
        if (port == 0 || port > 65535) {
            return 0;
        }
    }

    memset(&axlog_udp_addr, 0, sizeof(axlog_udp_addr));
    axlog_udp_addr.sin_family = AF_INET;
    axlog_udp_addr.sin_port = htons((uint16_t)port);
    axlog_udp_addr.sin_addr.s_addr = inet_addr(ip);
    if (axlog_udp_addr.sin_addr.s_addr == INADDR_NONE) {
        return 0;
    }

    axlog_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (axlog_sock < 0) {
        return 0;
    }
    axlog_udp_ready = 1;
    return 1;
}

/* Call once at program start. spike_name names the log file
 * (/data/axiom/logs/<spike_name>.log) and the result block. */
static void axiom_log_init(const char *spike_name)
{
    pthread_mutex_lock(&axlog_mutex);
    setvbuf(stdout, NULL, _IONBF, 0);

    snprintf(axlog_spike, sizeof(axlog_spike), "%s", spike_name);

    /* Safety rule: everything under /data/axiom/ only. */
    mkdir("/data", 0755); /* ignored if it exists */
    if (mkdir("/data/axiom", 0755) != 0 && errno != EEXIST) {
        printf("axiom_log: mkdir /data/axiom failed errno=%d\n", errno);
    }
    if (mkdir("/data/axiom/logs", 0755) != 0 && errno != EEXIST) {
        printf("axiom_log: mkdir /data/axiom/logs failed errno=%d\n", errno);
    }

    char path[256];
    snprintf(path, sizeof(path), "/data/axiom/logs/%s.log", axlog_spike);

    /* Rule 1: the exact FTP path is printed at program start, before any
     * channel can fail. */
    printf("axiom_log: FTP path of this log: %s\n", path);

    /* Open O_APPEND: signal_guard writes the same path through a separate
     * O_APPEND descriptor.  A plain fopen("w") FILE* keeps its own offset
     * and would overwrite fatal-signal lines written after its last flush. */
    int log_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
    if (log_fd >= 0) {
        axlog_file = fdopen(log_fd, "a");
        if (!axlog_file) close(log_fd);
    }
    if (!axlog_file) {
        printf("axiom_log: open %s failed errno=%d (%s)\n", path, errno,
               strerror(errno));
    }

    axlog_udp_init();

    char line[320];
    snprintf(line, sizeof(line),
             "axiom_log: file=%s udp=%s target=%s screen=%s cap=%u lines",
             axlog_file ? "ok" : "FAILED", axlog_udp_ready ? "armed" : "off",
             axlog_udp_ready ? "/data/axiom/log_target.txt" : "n/a",
             axlog_screen ? "on" : "off", (unsigned)AXIOM_LOG_MAX_LINES);
    axlog_emit_locked(line, 1);
    pthread_mutex_unlock(&axlog_mutex);
}

/* Install the on-screen mirror (display path may not exist yet; the program
 * decides when the callback actually draws). Pass NULL to disable. */
static void axiom_log_set_screen(axiom_log_screen_fn fn)
{
    pthread_mutex_lock(&axlog_mutex);
    axlog_screen = fn;
    pthread_mutex_unlock(&axlog_mutex);
}

/* Caller holds axlog_mutex.  Crash breadcrumb only; no log/UDP/screen. */
static void axlog_write_last_step_locked(const char *step)
{
    FILE *f = fopen("/data/axiom/logs/last_step.txt", "w");
    if (f) {
        fprintf(f, "%s\n", step);
        fflush(f);
        fsync(fileno(f)); /* best effort */
        fclose(f);
    }
}

/* Quiet progress breadcrumb: updates last_step.txt without emitting a P4.log
 * line.  Used for high-frequency locations (every constructor) so a crash
 * still has an exact lp64 offset without flooding the console log. */
static void axiom_log_breadcrumb(const char *step)
{
    if (!step) return;
    pthread_mutex_lock(&axlog_mutex);
    axlog_write_last_step_locked(step);
    pthread_mutex_unlock(&axlog_mutex);
}

/* Progress marker: one log line + last_step.txt (crash breadcrumb) + screen. */
static void axiom_log_step(const char *step)
{
    char line[320];
    snprintf(line, sizeof(line), "STEP: %s", step);

    pthread_mutex_lock(&axlog_mutex);
    axlog_write_last_step_locked(step);
    axlog_emit_locked(line, 0);
    axiom_log_screen_fn screen = axlog_screen;
    pthread_mutex_unlock(&axlog_mutex);
    if (screen) {
        screen(step);
    }
}

/* Regular log line; tracks the first error line (FAIL/FATAL/FAILED). */
static void axiom_log(const char *fmt, ...)
{
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    line[sizeof(line) - 1] = '\0';

    pthread_mutex_lock(&axlog_mutex);
    if (axlog_first_error[0] == '\0' &&
        (strstr(line, "FAIL") != NULL || strstr(line, "FATAL") != NULL ||
         strstr(line, "FAILED") != NULL)) {
        snprintf(axlog_first_error, sizeof(axlog_first_error), "%s", line);
    }
    axlog_emit_locked(line, 0);
    pthread_mutex_unlock(&axlog_mutex);
}

/* Same as axiom_log, but the line is deliberately EXCLUDED from first-error
 * tracking. Use for expected misses recorded while probing (optional paths
 * that may not exist, modules that may legitimately be absent, a variant
 * attempt that failed): they are data points, not probe failures, and must
 * not become the result block's "first error" (attempt 4 reported a benign
 * errno=2 directory listing as the cause of the run's failure). */
static void axiom_log_soft(const char *fmt, ...)
{
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    line[sizeof(line) - 1] = '\0';
    pthread_mutex_lock(&axlog_mutex);
    axlog_emit_locked(line, 0);
    pthread_mutex_unlock(&axlog_mutex);
}

/* The ONE compact end-of-run block (rule 6). Always written, cap or not. */
static void axiom_log_result(const char *verdict, const char *key_values,
                             const char *first_error)
{
    char hdr[128];
    char err_line[600];
    err_line[0] = '\0';

    pthread_mutex_lock(&axlog_mutex);
    snprintf(hdr, sizeof(hdr), "=== AXIOM RESULT: %s ===",
             axlog_spike[0] ? axlog_spike : "UNKNOWN");
    axlog_emit_locked(hdr, 1);
    axlog_emit_locked(verdict, 1);
    if (key_values && key_values[0]) {
        axlog_emit_locked(key_values, 1);
    }
    const char *err = first_error ? first_error : axlog_first_error;
    if (err && err[0]) {
        snprintf(err_line, sizeof(err_line), "first error: %s", err);
        axlog_emit_locked(err_line, 1);
    }
    axlog_emit_locked("=== END ===", 1);
    axiom_log_screen_fn screen = axlog_screen;
    pthread_mutex_unlock(&axlog_mutex);

    if (screen) {
        screen(hdr);
        screen(verdict);
        if (key_values && key_values[0]) {
            screen(key_values);
        }
        if (err_line[0]) {
            screen(err_line);
        }
        screen("=== END ===");
    }
}

/* Channel status line + close. Call right before returning from main(). */
static void axiom_log_shutdown(void)
{
    char line[320];
    pthread_mutex_lock(&axlog_mutex);
    snprintf(line, sizeof(line),
             "axiom_log: done. lines=%u dropped=%u file=%s udp=%s sent=%u err=%u",
             axlog_lines, axlog_dropped, axlog_file ? "ok" : "FAILED",
             axlog_udp_ready ? "armed" : "off", axlog_udp_sent, axlog_udp_err);
    axlog_emit_locked(line, 1);

    if (axlog_file) {
        fclose(axlog_file);
        axlog_file = NULL;
    }
    if (axlog_sock >= 0) {
        close(axlog_sock);
        axlog_sock = -1;
    }
    pthread_mutex_unlock(&axlog_mutex);
}

#endif /* AXIOM_LOG_H */
