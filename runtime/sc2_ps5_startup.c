/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Original SC2 native-application entry logging. No libc or allocation is
   available until the unmodified licensed application _start initializes it. */
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>

#if !defined(SC2_PS5) || !defined(SC2_PS5_INSTALL_ROOT)
#error "Compile the PS5 startup logger with an explicit approved install root"
#endif

/* Public kernel import ABI. The SDK supplies the types and open flags;
   these functions bind directly to libkernel, not its libc wrappers. */
extern int sceKernelOpen(const char *path, int flags, mode_t mode);
extern int64_t sceKernelRead(int descriptor, void *buffer, size_t length);
extern int64_t sceKernelWrite(int descriptor, const void *buffer, size_t length);
extern int sceKernelClose(int descriptor);
extern int sceKernelMkdir(const char *path, mode_t mode);
extern int sceKernelFstat(int descriptor, struct stat *status);
extern int sceKernelFlock(int descriptor, int operation);
extern int sceKernelRename(const char *from, const char *to);
extern uint64_t sceKernelGetProcessTimeCounter(void);
extern pid_t getpid(void); /* Supplied by the application libkernel import. */
extern const char sc2_ps5_build_id[] __attribute__((weak));
extern void *__real_malloc(size_t bytes);
extern void _start(void *parameters, void (*loader_teardown)(void)) __attribute__((noreturn));

static const char sc2_startup_root[] = SC2_PS5_INSTALL_ROOT;
static unsigned sc2_startup_sequence;
static int sc2_run_descriptor = -1;
static unsigned sc2_normal_bytes, sc2_fault_bytes, sc2_limit_reported;
static const char sc2_report_directory[] = SC2_PS5_INSTALL_ROOT "/reports";
static const char sc2_report_lock[] = SC2_PS5_INSTALL_ROOT "/reports/.run-lock";
static const char sc2_report_next[] = SC2_PS5_INSTALL_ROOT "/reports/.run-next";
static const char sc2_slot_prefix[] = "SC2 run-slot v2 slot=";
static const char sc2_limit_marker[] = "SC2 report normal byte limit reached\n";

enum {
    SC2_RUN_SLOTS = 6,
    SC2_REPORT_CAP = 2 * 1024 * 1024,
    SC2_FAULT_CAP = 16 * 1024,
    SC2_NORMAL_CAP = SC2_REPORT_CAP - SC2_FAULT_CAP - (sizeof sc2_limit_marker - 1),
    SC2_SLOT_HEADER_BYTES = sizeof "SC2 run-slot v2 slot=0 generation=0000000000000000 run=0000000000000000 pid=00000000\n" - 1,
    SC2_NATIVE_ENOENT = 0x80020002u,
    SC2_SLOT_PRESERVED = 1,
};
_Static_assert(__atomic_always_lock_free(sizeof(unsigned), 0), "report counters must be lock-free");

static int sc2_prefix(const char *value, const char *prefix)
{
    while (*prefix) if (*value++ != *prefix++) return 0;
    return 1;
}

/* Defense in depth for callers compiling this TU without the host helper.
   The root is fixed build metadata, never a loader CWD or a user argument. */
static int sc2_root_allowed(void)
{
    const char *root = sc2_startup_root;
    size_t i = 0, component = 0;
    if (sc2_prefix(root, "/mnt/usb")) {
        i = 8;
        if (root[i] < '0' || root[i] > '9') return 0;
        while (root[i] >= '0' && root[i] <= '9') ++i;
        if (root[i] != '/' || !root[i + 1]) return 0;
    } else return 0;
    for (i = 0; root[i]; ++i) {
        const unsigned char c = (unsigned char)root[i];
        if (i >= 384 || c < 32 || c == 127 || c == 92) return 0;
        if (c == '/') {
            if (i && (!component || (component == 1 && root[i - 1] == '.') ||
                (component == 2 && root[i - 1] == '.' && root[i - 2] == '.'))) return 0;
            component = 0;
        } else ++component;
    }
    return component && !(component == 1 && root[i - 1] == '.') &&
        !(component == 2 && root[i - 1] == '.' && root[i - 2] == '.');
}

/* This is used only while writing an unpublished header on the entry thread. */
static int sc2_write_all(int fd, const char *data, size_t size)
{
    size_t at = 0;
    while (at < size) {
        const int64_t wrote = sceKernelWrite(fd, data + at, size - at);
        if (wrote < 0) return (int)wrote;
        if (!wrote || (uint64_t)wrote > size - at) return 1;
        at += (size_t)wrote;
    }
    return 0;
}
static size_t sc2_append_text(char *out, size_t at, const char *text)
{
    while (*text && at + 1 < 512u) out[at++] = *text++;
    out[at] = 0;
    return at;
}
static size_t sc2_append_hex(char *out, size_t at, uint64_t value, unsigned digits)
{
    while (digits && at + 1 < 512u) {
        --digits;
        out[at++] = "0123456789abcdef"[(value >> (digits * 4)) & 15];
    }
    out[at] = 0;
    return at;
}
static void sc2_slot_path(char *path, unsigned slot)
{
    size_t at = sc2_append_text(path, 0, sc2_report_directory);
    at = sc2_append_text(path, at, "/slot-");
    at = sc2_append_hex(path, at, slot, 1);
    (void)sc2_append_text(path, at, ".log");
}

static int sc2_file_status(int fd)
{
    struct stat status;
    const int result = sceKernelFstat(fd, &status);
    if (result != 0) return result;
    /* USB can report a zero link count for a regular file. A staging file
       is always exclusively created, so this check never permits truncation. */
    if (!S_ISREG(status.st_mode) || status.st_nlink > 1) {
        const uint32_t metadata = ((uint32_t)status.st_mode << 16) | status.st_nlink;
        return metadata ? (int)metadata : 1;
    }
    return 0;
}

static int sc2_read_hex(const char *text, unsigned digits, uint64_t *value)
{
    *value = 0;
    for (unsigned i = 0; i < digits; ++i) {
        const char ch = text[i];
        unsigned nibble;
        if (ch >= '0' && ch <= '9') nibble = (unsigned)(ch - '0');
        else if (ch >= 'a' && ch <= 'f') nibble = (unsigned)(ch - 'a') + 10u;
        else return 0;
        *value = (*value << 4) | nibble;
    }
    return 1;
}

static int sc2_read_slot(unsigned slot, uint64_t *generation)
{
    char path[512], header[SC2_SLOT_HEADER_BYTES];
    sc2_slot_path(path, slot);
    const int fd = sceKernelOpen(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0);
    *generation = 0;
    if ((uint32_t)fd == SC2_NATIVE_ENOENT) return 0;
    if (fd < 0) return fd;
    size_t at = 0;
    int status = sc2_file_status(fd);
    if (!status) {
        while (at < sizeof header) {
            const int64_t n = sceKernelRead(fd, header + at, sizeof header - at);
            if (n < 0) { status = (int)n; break; }
            if (!n || (uint64_t)n > sizeof header - at) break;
            at += (size_t)n;
        }
    }
    (void)sceKernelClose(fd);
    if (status) return status;
    if (at != sizeof header || !sc2_prefix(header, sc2_slot_prefix)) return SC2_SLOT_PRESERVED;
    const char *field = header + sizeof sc2_slot_prefix - 1;
    if (*field++ != (char)('0' + slot) || !sc2_prefix(field, " generation=")) return SC2_SLOT_PRESERVED;
    field += sizeof " generation=" - 1;
    if (!sc2_read_hex(field, 16, generation) || !*generation) return SC2_SLOT_PRESERVED;
    field += 16;
    uint64_t identity;
    if (!sc2_prefix(field, " run=")) return SC2_SLOT_PRESERVED;
    field += sizeof " run=" - 1;
    if (!sc2_read_hex(field, 16, &identity)) return SC2_SLOT_PRESERVED;
    field += 16;
    if (!sc2_prefix(field, " pid=")) return SC2_SLOT_PRESERVED;
    field += sizeof " pid=" - 1;
    return sc2_read_hex(field, 8, &identity) && field[8] == '\n' ? 0 : SC2_SLOT_PRESERVED;
}

static size_t sc2_report_header(char *header, unsigned slot, uint64_t generation,
                                const char *issue, int status)
{
    const pid_t pid = getpid();
    size_t at = sc2_append_text(header, 0, sc2_slot_prefix);
    at = sc2_append_hex(header, at, slot, 1);
    at = sc2_append_text(header, at, " generation=");
    at = sc2_append_hex(header, at, generation, 16);
    at = sc2_append_text(header, at, " run=");
    at = sc2_append_hex(header, at, sceKernelGetProcessTimeCounter(), 16);
    at = sc2_append_text(header, at, " pid=");
    at = sc2_append_hex(header, at, pid > 0 ? (uint32_t)pid : 0u, 8);
    at = sc2_append_text(header, at, "\n1 application entry before CRT\n2 ");
    at = sc2_append_text(header, at, sc2_ps5_build_id ? sc2_ps5_build_id : "SC2 build-id: legacy/unembedded");
    at = sc2_append_text(header, at, "\n");
    if (issue) {
        at = sc2_append_text(header, at, "3 report-init: exclusive fallback; step=");
        at = sc2_append_text(header, at, issue);
        at = sc2_append_text(header, at, " status=0x");
        at = sc2_append_hex(header, at, (uint32_t)status, 8);
        at = sc2_append_text(header, at, "\n");
    }
    return at;
}

static void sc2_report_ready(int fd, size_t at, unsigned sequence)
{
    sc2_run_descriptor = fd;
    sc2_normal_bytes = (unsigned)at;
    sc2_startup_sequence = sequence;
}

/* O_EXCL also protects a free slot from a concurrently starting fallback.
   Only replace an occupied, recognized slot while holding the process lock. */
static const char *sc2_open_rotating_report(int *status)
{
    const int lock = sceKernelOpen(sc2_report_lock, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK, (mode_t)0600);
    if (lock < 0) { *status = lock; return "lock-open"; }
    const char *step = "lock-stat-mode-links";
    int fd = -1;
    if ((*status = sc2_file_status(lock)) != 0) goto failed;
    step = "lock-flock";
    if ((*status = sceKernelFlock(lock, LOCK_EX | LOCK_NB)) != 0) goto failed;

    unsigned oldest_slot = 0;
    uint64_t oldest = UINT64_MAX, newest = 0;
    step = "slot-scan";
    for (unsigned slot = 0; slot < SC2_RUN_SLOTS; ++slot) {
        uint64_t generation;
        *status = sc2_read_slot(slot, &generation);
        if (*status == SC2_SLOT_PRESERVED) continue;
        if (*status != 0) goto failed;
        if (generation < oldest) { oldest_slot = slot; oldest = generation; }
        if (generation > newest) newest = generation;
    }
    if (newest == UINT64_MAX) { step = "generation-limit"; goto failed; }
    if (oldest == UINT64_MAX) { step = "no-reusable-slot"; goto failed; }

    char path[512], header[512];
    sc2_slot_path(path, oldest_slot);
    const size_t at = sc2_report_header(header, oldest_slot, newest + 1, NULL, 0);
    const int flags = O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_NOFOLLOW;
    step = oldest ? "stage-create" : "slot-create";
    fd = sceKernelOpen(oldest ? sc2_report_next : path, flags, (mode_t)0600);
    if (fd < 0) { *status = fd; goto failed; }
    if (oldest) {
        step = "stage-stat-mode-links";
        if ((*status = sc2_file_status(fd)) != 0) goto failed;
    }
    step = "header-write";
    if ((*status = sc2_write_all(fd, header, at)) != 0) goto failed;
    if (oldest) {
        step = "slot-rename";
        if ((*status = sceKernelRename(sc2_report_next, path)) != 0) goto failed;
    }
    sc2_report_ready(fd, at, 2u);
    return NULL;

failed:
    if (fd >= 0) (void)sceKernelClose(fd);
    (void)sceKernelClose(lock);
    return step;
}

static void sc2_begin_run_report(void)
{
    if (!sc2_root_allowed()) return;
    (void)sceKernelMkdir(sc2_report_directory, (mode_t)0700);
    const int directory = sceKernelOpen(sc2_report_directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
    if (directory < 0 || sceKernelClose(directory) < 0) return;

    int status = 0;
    const char *step = sc2_open_rotating_report(&status);
    if (!step) return;

    /* The legacy logger proved this creation path on USB. Generation zero
       marks a fallback slot that must be archived before it can be reclaimed. */
    for (unsigned slot = 0; slot < SC2_RUN_SLOTS; ++slot) {
        char path[512], header[512];
        sc2_slot_path(path, slot);
        const size_t at = sc2_report_header(header, slot, 0, step, status);
        const int fd = sceKernelOpen(path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_NOFOLLOW, (mode_t)0600);
        if (fd < 0) continue;
        if (!sc2_write_all(fd, header, at)) sc2_report_ready(fd, at, 3u);
        else (void)sceKernelClose(fd);
        return;
    }
}

static int sc2_reserve(unsigned *used, unsigned limit, unsigned bytes)
{
    unsigned previous = __atomic_load_n(used, __ATOMIC_RELAXED);
    while (bytes <= limit - previous) {
        if (__atomic_compare_exchange_n(used, &previous, previous + bytes, 1,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return 1;
    }
    return 0;
}

/* Only kernel calls and stack/scalar data, safe before CRT initialization.
   One bounded record is appended per stage; logging failure never stops boot. */
__attribute__((visibility("default"))) void sc2_ps5_log_stage(const char *stage)
{
    char record[524];
    char digits[10];
    size_t used = 0, digit_count = 0, i;
    unsigned sequence;
    if (sc2_run_descriptor < 0) return;
    if (!stage) stage = "(null stage)";
    sequence = __atomic_add_fetch(&sc2_startup_sequence, 1u, __ATOMIC_RELAXED);
    do { digits[digit_count++] = (char)('0' + sequence % 10u); sequence /= 10u; } while (sequence);
    while (digit_count) record[used++] = digits[--digit_count];
    record[used++] = ' ';
    for (i = 0; i < 512 && stage[i]; ++i)
        record[used++] = stage[i] == '\n' || stage[i] == '\r' ? ' ' : stage[i];
    record[used++] = '\n';
    if (sc2_reserve(&sc2_normal_bytes, SC2_NORMAL_CAP, (unsigned)used))
        (void)sceKernelWrite(sc2_run_descriptor, record, used);
    else if (!__atomic_exchange_n(&sc2_limit_reported, 1u, __ATOMIC_RELAXED))
        (void)sceKernelWrite(sc2_run_descriptor, sc2_limit_marker, sizeof sc2_limit_marker - 1);
}

/* Fault handling uses only this preopened sink. No open, allocation,
   formatting runtime, unwinding or instruction-memory reads in the handler. */
int sc2_ps5_fault_sink_ready(void) { return sc2_run_descriptor >= 0; }
void sc2_ps5_write_fault_line(const char *text, size_t length)
{
    char line[524], digits[10];
    size_t used = 0, count = 0, at;
    unsigned sequence;
    if (sc2_run_descriptor < 0 || !text) return;
    sequence = __atomic_add_fetch(&sc2_startup_sequence, 1u, __ATOMIC_RELAXED);
    do { digits[count++] = (char)('0' + sequence % 10); sequence /= 10; } while (sequence);
    while (count) line[used++] = digits[--count];
    line[used++] = ' ';
    if (length > 512) length = 512;
    for (at = 0; at < length; ++at)
        line[used++] = text[at] == '\n' || text[at] == '\r' ? ' ' : text[at];
    line[used++] = '\n';
    if (sc2_reserve(&sc2_fault_bytes, SC2_FAULT_CAP, (unsigned)used))
        (void)sceKernelWrite(sc2_run_descriptor, line, used);
}

/* Record pointer values only. Never read instructions in PS5 execute-only
   text to identify a module. Imported anchors can help compare crash ranges. */
void sc2_ps5_log_address(const char *label, uintptr_t address)
{
    char line[512];
    size_t at = sc2_append_text(line, 0, label);
    at = sc2_append_text(line, at, "=0x");
    (void)sc2_append_hex(line, at, (uint64_t)address, 16);
    sc2_ps5_log_stage(line);
}

/* This marker runs when the licensed CRT enters its constructor array. It
   does not claim all constructors completed or that main/gameplay was reached. */
__attribute__((constructor(101))) static void sc2_ps5_constructors_entered(void)
{
    sc2_ps5_log_stage("CRT constructor array entered");
}

/* The licensed CRT offers this weak hook before its normal exit/atexit path.
   Record the real result without replacing platform termination or cleanup. */
void catchReturnFromMain(int status)
{
    char number[12];
    size_t at = sizeof(number) - 1;
    unsigned value = status < 0 ? 0u - (unsigned)status : (unsigned)status;
    number[at] = 0;
    do { number[--at] = (char)('0' + value % 10u); value /= 10u; } while (value);
    if (status < 0) number[--at] = '-';
    sc2_ps5_log_stage("CRT: main returned; status follows");
    sc2_ps5_log_stage(number + at);
}

__attribute__((noreturn, visibility("default")))
void sc2_ps5_start(void *parameters, void (*loader_teardown)(void))
{
    sc2_begin_run_report();
    sc2_ps5_log_address("anchor app entry", (uintptr_t)&sc2_ps5_start);
    sc2_ps5_log_address("anchor libkernel open", (uintptr_t)&sceKernelOpen);
    sc2_ps5_log_address("anchor libc malloc", (uintptr_t)&__real_malloc);
    _start(parameters, loader_teardown);
}
