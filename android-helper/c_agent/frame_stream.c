#define _GNU_SOURCE
#include "frame_stream.h"
#include "binder_dump.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static atomic_int g_stop_reason = -1;
static atomic_int g_done = 0;
static atomic_int g_worker_pgid = 0;
static atomic_uint_fast64_t g_lease_deadline_ns = 0;

static uint64_t now_clock_ns(clockid_t clk) {
    struct timespec ts;
    if (clock_gettime(clk, &ts) != 0) _exit(20);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void request_stop(int reason) {
    int expected = -1;
    (void)atomic_compare_exchange_strong(&g_stop_reason, &expected, reason);
}

static void on_term_signal(int sig) {
    (void)sig;
    request_stop(PFCS_EXIT_SIGNAL);
}

static int valid_session_id(const char* s) {
    if (!s || !s[0]) return 0;
    size_t n = strlen(s);
    if (n > PFCS_MAX_SESSION_LEN) return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '_' && c != '-') return 0;
    }
    return 1;
}

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void* watchdog_thread_main(void* arg) {
    (void)arg;
    while (!atomic_load(&g_done)) {
        uint64_t now = now_clock_ns(CLOCK_BOOTTIME);
        uint64_t deadline = atomic_load(&g_lease_deadline_ns);
        if (deadline > 0 && now >= deadline) {
            request_stop(PFCS_EXIT_LEASE_EXPIRED);
        }
        int reason = atomic_load(&g_stop_reason);
        if (reason >= 0) {
            int ticks = (reason == PFCS_EXIT_USER_STOP) ? 50 : 6;
            for (int i = 0; i < ticks && !atomic_load(&g_done); ++i) {
                struct timespec sl = { 0, 50000000L };
                nanosleep(&sl, NULL);
            }
            if (!atomic_load(&g_done)) {
                int pg = atomic_load(&g_worker_pgid);
                if (pg > 0) kill(-(pid_t)pg, SIGKILL);
                _exit(10 + reason);
            }
            return NULL;
        }
        struct timespec sl = { 0, 50000000L };
        nanosleep(&sl, NULL);
    }
    return NULL;
}

static int count_live_in_pgid(pid_t pgid, uid_t uid, int send_kill) {
    if (pgid <= 0) return 0;
    DIR* dir = opendir("/proc");
    if (!dir) return -1;
    int alive = 0;
    struct dirent* de;
    while ((de = readdir(dir)) != NULL) {
        const char* name = de->d_name;
        if (!isdigit((unsigned char)name[0])) continue;
        int all_digits = 1;
        for (const char* p = name; *p; ++p) {
            if (!isdigit((unsigned char)*p)) { all_digits = 0; break; }
        }
        if (!all_digits) continue;

        long pid_num = strtol(name, NULL, 10);
        if (pid_num <= 0) continue;

        char pdir[64];
        snprintf(pdir, sizeof(pdir), "/proc/%ld", pid_num);
        struct stat st;
        if (stat(pdir, &st) != 0 || st.st_uid != uid) continue;

        char spath[80];
        snprintf(spath, sizeof(spath), "/proc/%ld/stat", pid_num);
        int fd = open(spath, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char sbuf[1024];
        ssize_t n = read(fd, sbuf, sizeof(sbuf) - 1);
        close(fd);
        if (n <= 0) continue;
        sbuf[n] = '\0';

        char* rp = strrchr(sbuf, ')');
        if (!rp || rp[1] != ' ') continue;
        char state = '\0';
        long ppid = 0;
        long pgrp = 0;
        if (sscanf(rp + 2, "%c %ld %ld", &state, &ppid, &pgrp) != 3) continue;
        if ((pid_t)pgrp == pgid && state != 'Z' && state != 'X') {
            alive++;
            if (send_kill) {
                pid_t p = (pid_t)strtol(name, NULL, 10);
                if (p > 0) kill(p, SIGKILL);
            }
        }
    }
    closedir(dir);
    return alive;
}

typedef struct byte_buf {
    uint8_t* data;
    size_t len;
    size_t cap;
} byte_buf_t;

static void bbuf_free(byte_buf_t* b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int bbuf_reserve(byte_buf_t* b, size_t need) {
    if (need <= b->cap) return 0;
    size_t ncap = b->cap ? b->cap : 4096;
    while (ncap < need) {
        if (ncap > (SIZE_MAX / 2)) { ncap = need; break; }
        ncap *= 2;
    }
    uint8_t* p = (uint8_t*)realloc(b->data, ncap);
    if (!p) return -1;
    b->data = p;
    b->cap = ncap;
    return 0;
}

static int bbuf_append(byte_buf_t* b, const uint8_t* src, size_t n) {
    if (n == 0) return 0;
    if (bbuf_reserve(b, b->len + n) != 0) return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 0;
}

static void bbuf_consume(byte_buf_t* b, size_t n) {
    if (n >= b->len) {
        b->len = 0;
        return;
    }
    memmove(b->data, b->data + n, b->len - n);
    b->len -= n;
}

typedef struct controller_state {
    char session[PFCS_MAX_SESSION_LEN + 1];
    int backend_mode;
    pid_t worker_pid;
    pid_t worker_pgid;
    int worker_cmd_fd;
    int worker_out_fd;
    uint32_t worker_gen;
    uint64_t last_spawn_ns;
    int consecutive_failures;
    int binder_ready;
    int dumpsys_safe;
    uint32_t last_unreaped;
    int stop_after_batch;
    int stdin_closed;
    uint64_t stop_drain_deadline_ns;
    byte_buf_t stdin_buf;
    byte_buf_t inner_buf;
} controller_t;

static int write_stdout_frame(uint16_t kind, uint32_t req_id, uint32_t worker_gen,
                              uint32_t flags, const uint8_t* payload, uint32_t payload_len,
                              int exiting) {
    uint8_t hdr[PFCS_HEADER_SIZE];
    pfcs_header_t h;
    h.version = PFCS_VERSION;
    h.kind = kind;
    h.request_id = req_id;
    h.worker_gen = worker_gen;
    h.flags = flags;
    h.payload_len = payload_len;
    pfcs_encode_header(hdr, &h);

    uint64_t deadline = now_clock_ns(CLOCK_BOOTTIME) + (exiting ? 100000000ULL : 2000000000ULL);
    const uint8_t* parts[2] = { hdr, payload };
    size_t lens[2] = { PFCS_HEADER_SIZE, payload_len };

    for (int p = 0; p < 2; ++p) {
        size_t off = 0;
        while (off < lens[p]) {
            if (now_clock_ns(CLOCK_BOOTTIME) >= deadline) return -1;
            if (!exiting && atomic_load(&g_stop_reason) >= 0 &&
                atomic_load(&g_stop_reason) != PFCS_EXIT_USER_STOP) {
                return -1;
            }
            ssize_t n = write(STDOUT_FILENO, parts[p] + off, lens[p] - off);
            if (n > 0) {
                off += (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                struct pollfd pfd;
                pfd.fd = STDOUT_FILENO;
                pfd.events = POLLOUT;
                pfd.revents = 0;
                (void)poll(&pfd, 1, 20);
            } else {
                return -1;
            }
        }
    }
    return 0;
}

static int reap_worker(controller_t* c, uint32_t* out_unreaped) {
    if (out_unreaped) *out_unreaped = 0;
    if (c->worker_cmd_fd >= 0) { close(c->worker_cmd_fd); c->worker_cmd_fd = -1; }
    if (c->worker_out_fd >= 0) { close(c->worker_out_fd); c->worker_out_fd = -1; }
    c->inner_buf.len = 0;

    if (c->worker_pid <= 0) return 0;

    pid_t pid = c->worker_pid;
    pid_t pgid = c->worker_pgid;
    uid_t uid = geteuid();
    int reaped_b = 0;

    kill(-pgid, SIGKILL);
    kill(pid, SIGKILL);

    uint64_t deadline = now_clock_ns(CLOCK_MONOTONIC) + 200000000ULL;
    int live = 0;
    for (;;) {
        if (!reaped_b) {
            int wstatus = 0;
            pid_t r = waitpid(pid, &wstatus, WNOHANG);
            if (r == pid || (r < 0 && errno == ECHILD)) reaped_b = 1;
        }
        live = count_live_in_pgid(pgid, uid, 1);
        if (reaped_b && live == 0) break;
        if (now_clock_ns(CLOCK_MONOTONIC) >= deadline) break;
        kill(-pgid, SIGKILL);
        if (!reaped_b) kill(pid, SIGKILL);
        struct timespec sl = { 0, 10000000L };
        nanosleep(&sl, NULL);
    }

    if (!reaped_b) {
        int wstatus = 0;
        if (waitpid(pid, &wstatus, WNOHANG) == pid) reaped_b = 1;
    }
    live = count_live_in_pgid(pgid, uid, 0);
    uint32_t unreaped = 0;
    if (live < 0) unreaped = 1;
    else unreaped = (uint32_t)live;
    if (!reaped_b) unreaped += 1;

    c->worker_pid = -1;
    c->worker_pgid = -1;
    atomic_store(&g_worker_pgid, 0);
    c->last_unreaped = unreaped;
    if (out_unreaped) *out_unreaped = unreaped;
    return unreaped == 0 ? 0 : -1;
}

static int spawn_worker(controller_t* c, uint64_t batch_deadline_boot) {
    if (c->worker_pid > 0) return 0;
    if (c->consecutive_failures >= 3) {
        request_stop(PFCS_EXIT_WORKER_FAILED);
        return -1;
    }

    /* Rate-limit respawns to >= 500 ms interval. */
    if (c->last_spawn_ns != 0) {
        uint64_t next_ok = c->last_spawn_ns + 500000000ULL;
        while (now_clock_ns(CLOCK_MONOTONIC) < next_ok) {
            if (batch_deadline_boot > 0 && now_clock_ns(CLOCK_BOOTTIME) >= batch_deadline_boot) return -1;
            if (atomic_load(&g_stop_reason) >= 0) return -1;
            struct timespec sl = { 0, 10000000L };
            nanosleep(&sl, NULL);
        }
    }

    c->last_spawn_ns = now_clock_ns(CLOCK_MONOTONIC);

    int cmd_pipe[2] = { -1, -1 };
    int out_pipe[2] = { -1, -1 };
    if (pipe2(cmd_pipe, O_CLOEXEC) != 0) {
        c->consecutive_failures++;
        return -1;
    }
    if (pipe2(out_pipe, O_CLOEXEC) != 0) {
        close(cmd_pipe[0]);
        close(cmd_pipe[1]);
        c->consecutive_failures++;
        return -1;
    }

    uint32_t next_gen = c->worker_gen + 1;
    pid_t pid_a = getpid();
    pid_t child = fork();
    if (child < 0) {
        close(cmd_pipe[0]); close(cmd_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        c->consecutive_failures++;
        return -1;
    }
    if (child == 0) {
        if (setpgid(0, 0) != 0) _exit(126);
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) _exit(126);
        if (getppid() != pid_a) _exit(127);

        close(cmd_pipe[1]);
        close(out_pipe[0]);

        /* Ensure pipes are above STDERR before redirecting std fds to /dev/null. */
        int cfd = cmd_pipe[0];
        int ofd = out_pipe[1];
        if (cfd <= STDERR_FILENO) {
            int moved = fcntl(cfd, F_DUPFD_CLOEXEC, 3);
            if (moved < 0) _exit(126);
            close(cfd);
            cfd = moved;
        }
        if (ofd <= STDERR_FILENO) {
            int moved = fcntl(ofd, F_DUPFD_CLOEXEC, 3);
            if (moved < 0) _exit(126);
            close(ofd);
            ofd = moved;
        }
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        pfcs_run_binder_worker(cfd, ofd, next_gen, c->backend_mode);
        _exit(0);
    }

    (void)setpgid(child, child);
    close(cmd_pipe[0]);
    close(out_pipe[1]);
    (void)set_nonblock(cmd_pipe[1]);
    (void)set_nonblock(out_pipe[0]);

    c->worker_pid = child;
    c->worker_pgid = child;
    atomic_store(&g_worker_pgid, (int)child);
    c->worker_cmd_fd = cmd_pipe[1];
    c->worker_out_fd = out_pipe[0];
    c->worker_gen = next_gen;
    c->last_spawn_ns = now_clock_ns(CLOCK_MONOTONIC);
    c->inner_buf.len = 0;

    /* Wait briefly for PFCS_INNER_READY so HELLO/batch sees binder_ready & dumpsys_safe. */
    uint64_t ready_deadline = now_clock_ns(CLOCK_BOOTTIME) + 800000000ULL;
    if (batch_deadline_boot > 0 && batch_deadline_boot < ready_deadline) {
        ready_deadline = batch_deadline_boot;
    }
    int got_ready = 0;
    while (!got_ready && now_clock_ns(CLOCK_BOOTTIME) < ready_deadline && atomic_load(&g_stop_reason) < 0) {
        struct pollfd pfd;
        pfd.fd = c->worker_out_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, 15);
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) continue;
        if (pfd.revents & (POLLIN | POLLHUP)) {
            uint8_t tmp[256];
            ssize_t n = read(c->worker_out_fd, tmp, sizeof(tmp));
            if (n > 0) {
                if (bbuf_append(&c->inner_buf, tmp, (size_t)n) != 0) break;
                while (c->inner_buf.len >= PFCS_INNER_HEADER_SIZE) {
                    uint32_t m_gen = pfcs_get_u32(c->inner_buf.data + 4);
                    uint16_t m_kind = pfcs_get_u16(c->inner_buf.data + 10);
                    uint32_t m_aux = pfcs_get_u32(c->inner_buf.data + 12);
                    size_t need = PFCS_INNER_HEADER_SIZE + (m_kind == PFCS_INNER_DATA ? m_aux : 0);
                    if (c->inner_buf.len < need) break;
                    if (m_gen == c->worker_gen && m_kind == PFCS_INNER_READY) {
                        c->binder_ready = (m_aux & 1u) ? 1 : 0;
                        c->dumpsys_safe = (m_aux & 2u) ? 1 : 0;
                        got_ready = 1;
                    }
                    bbuf_consume(&c->inner_buf, need);
                }
            } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                break;
            }
        }
    }
    if (!got_ready) {
        uint32_t unreaped = 0;
        (void)reap_worker(c, &unreaped);
        c->consecutive_failures++;
        if (unreaped > 0 || c->consecutive_failures >= 3) {
            request_stop(PFCS_EXIT_WORKER_FAILED);
        }
        return -1;
    }
    return 0;
}

static int read_proc_stat(uint32_t pid, byte_buf_t* out, uint16_t* out_status) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%u/stat", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT || errno == ESRCH) {
            static const char msg[] = "No such file or directory\n";
            (void)bbuf_append(out, (const uint8_t*)msg, sizeof(msg) - 1);
            *out_status = PFCS_STATUS_MISSING;
            return 0;
        }
        *out_status = (errno == EACCES || errno == EPERM) ? PFCS_STATUS_PERMISSION_DENIED : PFCS_STATUS_IO_ERROR;
        return 0;
    }
    uint32_t cap = pfcs_section_cap(PFCS_SEC_PROCESS);
    uint8_t buf[4096];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            if (out->len + (size_t)n > cap) {
                close(fd);
                out->len = 0;
                *out_status = PFCS_STATUS_OVERFLOW;
                return 0;
            }
            if (bbuf_append(out, buf, (size_t)n) != 0) {
                close(fd);
                *out_status = PFCS_STATUS_IO_ERROR;
                return 0;
            }
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            close(fd);
            *out_status = PFCS_STATUS_IO_ERROR;
            return 0;
        }
    }
    close(fd);
    *out_status = PFCS_STATUS_OK;
    return 0;
}

static int handle_control_frame_in_flight(controller_t* c, const pfcs_header_t* h,
                                          const uint8_t* payload, uint64_t* batch_deadline_boot) {
    if (h->kind == PFCS_KIND_LEASE) {
        size_t slen = strlen(c->session);
        if (h->payload_len != slen || memcmp(payload, c->session, slen) != 0) {
            request_stop(PFCS_EXIT_BAD_CONTROL);
            return -1;
        }
        atomic_store(&g_lease_deadline_ns, now_clock_ns(CLOCK_BOOTTIME) + (uint64_t)PFCS_LEASE_MS * 1000000ULL);
        return 0;
    }
    if (h->kind == PFCS_KIND_STOP) {
        size_t slen = strlen(c->session);
        if (h->payload_len != 8u + slen || memcmp(payload + 8, c->session, slen) != 0) {
            request_stop(PFCS_EXIT_BAD_CONTROL);
            return -1;
        }
        uint32_t drain_ms = pfcs_get_u32(payload + 0);
        uint64_t stop_dl = now_clock_ns(CLOCK_BOOTTIME) + (uint64_t)drain_ms * 1000000ULL;
        c->stop_after_batch = 1;
        c->stop_drain_deadline_ns = stop_dl;
        if (batch_deadline_boot) {
            if (stop_dl < *batch_deadline_boot) *batch_deadline_boot = stop_dl;
        } else {
            request_stop(PFCS_EXIT_USER_STOP);
        }
        return 0;
    }
    request_stop(PFCS_EXIT_BAD_CONTROL);
    return -1;
}

static int drain_stdin_controls(controller_t* c, uint64_t* batch_deadline_boot) {
    uint8_t tmp[4096];
    for (;;) {
        ssize_t n = read(STDIN_FILENO, tmp, sizeof(tmp));
        if (n > 0) {
            if (c->stdin_buf.len + (size_t)n > 65536u) {
                request_stop(PFCS_EXIT_BAD_CONTROL);
                return -1;
            }
            if (bbuf_append(&c->stdin_buf, tmp, (size_t)n) != 0) {
                request_stop(PFCS_EXIT_BAD_CONTROL);
                return -1;
            }
        } else if (n == 0) {
            c->stdin_closed = 1;
            if (batch_deadline_boot && c->stop_after_batch) break;
            request_stop(PFCS_EXIT_INPUT_EOF);
            return -1;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else {
            request_stop(PFCS_EXIT_INPUT_EOF);
            return -1;
        }
    }

    while (c->stdin_buf.len >= PFCS_HEADER_SIZE) {
        pfcs_header_t h;
        int dr = pfcs_decode_header(c->stdin_buf.data, c->stdin_buf.len, &h);
        if (dr < 0) {
            request_stop(PFCS_EXIT_BAD_CONTROL);
            return -1;
        }
        if (dr == 0) break;
        if (c->stdin_buf.len < PFCS_HEADER_SIZE + h.payload_len) break;
        /* Only process LEASE / STOP while a batch is in-flight; leave BATCH_REQ for outer loop if idle. */
        if (batch_deadline_boot == NULL && h.kind == PFCS_KIND_BATCH_REQ) {
            return 0;
        }
        int rc = handle_control_frame_in_flight(c, &h, c->stdin_buf.data + PFCS_HEADER_SIZE, batch_deadline_boot);
        bbuf_consume(&c->stdin_buf, PFCS_HEADER_SIZE + h.payload_len);
        if (rc != 0) return -1;
    }
    return 0;
}

static int write_worker_cmd(controller_t* c, const uint8_t* data, size_t len, uint64_t deadline_boot) {
    size_t off = 0;
    while (off < len) {
        if (now_clock_ns(CLOCK_BOOTTIME) >= deadline_boot) return -1;
        ssize_t n = write(c->worker_cmd_fd, data + off, len - off);
        if (n > 0) {
            off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd;
            pfd.fd = c->worker_cmd_fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            (void)poll(&pfd, 1, 10);
        } else {
            return -1;
        }
    }
    return 0;
}

static int run_batch_request(controller_t* c, uint32_t req_id, const uint8_t* payload, uint32_t payload_len) {
    if (payload_len < 16u) {
        request_stop(PFCS_EXIT_BAD_CONTROL);
        return -1;
    }
    uint32_t pid = pfcs_get_u32(payload + 0);
    uint32_t sec_mask = pfcs_get_u32(payload + 4);
    uint32_t deadline_ms = pfcs_get_u32(payload + 8);
    uint16_t layer_len = pfcs_get_u16(payload + 12);
    uint16_t filter_len = pfcs_get_u16(payload + 14);
    if (layer_len > PFCS_MAX_LATENCY_LAYER || filter_len > PFCS_MAX_WINDOW_FILTER ||
        16u + (uint32_t)layer_len + (uint32_t)filter_len != payload_len) {
        request_stop(PFCS_EXIT_BAD_CONTROL);
        return -1;
    }
    if ((sec_mask & ~PFCS_SEC_ALL_MASK) != 0 || sec_mask == 0) {
        request_stop(PFCS_EXIT_BAD_CONTROL);
        return -1;
    }
    if ((sec_mask & PFCS_SEC_BIT(PFCS_SEC_LATENCY)) != 0 && layer_len == 0) {
        request_stop(PFCS_EXIT_BAD_CONTROL);
        return -1;
    }
    if (filter_len > 0) {
        if ((sec_mask & PFCS_SEC_BIT(PFCS_SEC_WINDOWS)) == 0) {
            request_stop(PFCS_EXIT_BAD_CONTROL);
            return -1;
        }
        const uint8_t* fp = payload + 16u + layer_len;
        for (uint16_t i = 0; i < filter_len; ++i) {
            unsigned char ch = fp[i];
            if (!isalnum(ch) && ch != '.' && ch != '_' && ch != '-' && ch != '/') {
                request_stop(PFCS_EXIT_BAD_CONTROL);
                return -1;
            }
        }
    }
    if (deadline_ms == 0) deadline_ms = PFCS_DEFAULT_DEADLINE_MS;
    if (deadline_ms < PFCS_MIN_DEADLINE_MS) deadline_ms = PFCS_MIN_DEADLINE_MS;
    if (deadline_ms > PFCS_MAX_DEADLINE_MS) deadline_ms = PFCS_MAX_DEADLINE_MS;

    uint64_t boot_before = now_clock_ns(CLOCK_BOOTTIME);
    uint64_t mono_before = now_clock_ns(CLOCK_MONOTONIC);
    uint64_t batch_deadline = boot_before + (uint64_t)deadline_ms * 1000000ULL;
    if (c->stop_after_batch && c->stop_drain_deadline_ns < batch_deadline) {
        batch_deadline = c->stop_drain_deadline_ns;
    }

    byte_buf_t sec_bufs[PFCS_SEC_MAX + 1];
    uint16_t sec_status[PFCS_SEC_MAX + 1];
    uint8_t sec_done[PFCS_SEC_MAX + 1];
    memset(sec_bufs, 0, sizeof(sec_bufs));
    for (unsigned i = 0; i <= PFCS_SEC_MAX; ++i) {
        sec_status[i] = PFCS_STATUS_IO_ERROR;
        sec_done[i] = 0;
    }

    uint32_t resp_flags = 0;
    uint32_t remote_mask = sec_mask & PFCS_SEC_REMOTE_MASK;
    uint32_t remote_total = 0;
    for (unsigned s = 1; s <= PFCS_SEC_MAX; ++s) {
        if (remote_mask & PFCS_SEC_BIT(s)) remote_total++;
    }

    uint32_t remote_done = 0;
    uint32_t used_binder = 0;
    uint32_t used_dumpsys = 0;
    uint32_t parallelism = 1;
    size_t batch_payload_bytes = 48u + (PFCS_SEC_MAX * 8u);
    int worker_ok = 1;
    uint32_t active_gen = c->worker_gen;

    /* 1. Send remote work to Process B FIRST so Process A can read /proc/<pid>/stat concurrently. */
    if (remote_total > 0) {
        if (c->worker_pid <= 0) {
            if (spawn_worker(c, batch_deadline) != 0) {
                worker_ok = 0;
                resp_flags |= PFCS_FLAG_WORKER_RECYCLED;
            }
        }
        active_gen = c->worker_gen;
        if (worker_ok) {
            uint8_t wcmd[PFCS_WORKER_CMD_HEADER_SIZE + PFCS_MAX_LATENCY_LAYER + PFCS_MAX_WINDOW_FILTER];
            pfcs_put_u32(wcmd + 0, req_id);
            pfcs_put_u32(wcmd + 4, c->worker_gen);
            pfcs_put_u32(wcmd + 8, remote_mask);
            pfcs_put_u32(wcmd + 12, deadline_ms);
            pfcs_put_u16(wcmd + 16, layer_len);
            pfcs_put_u16(wcmd + 18, filter_len);
            if (layer_len > 0) memcpy(wcmd + PFCS_WORKER_CMD_HEADER_SIZE, payload + 16, layer_len);
            if (filter_len > 0) memcpy(wcmd + PFCS_WORKER_CMD_HEADER_SIZE + layer_len, payload + 16 + layer_len, filter_len);
            if (write_worker_cmd(c, wcmd, PFCS_WORKER_CMD_HEADER_SIZE + layer_len + filter_len, batch_deadline) != 0) {
                uint32_t unreaped = 0;
                (void)reap_worker(c, &unreaped);
                c->consecutive_failures++;
                resp_flags |= PFCS_FLAG_WORKER_RECYCLED;
                if (unreaped > 0) resp_flags |= PFCS_FLAG_UNREAPED_DESCENDANT;
                worker_ok = 0;
            }
        }
    }

    /* 2. Process A reads /proc/<pid>/stat locally while Process B is dumping Binder services. */
    if (sec_mask & PFCS_SEC_BIT(PFCS_SEC_PROCESS)) {
        read_proc_stat(pid, &sec_bufs[PFCS_SEC_PROCESS], &sec_status[PFCS_SEC_PROCESS]);
        sec_done[PFCS_SEC_PROCESS] = 1;
        batch_payload_bytes += sec_bufs[PFCS_SEC_PROCESS].len;
    }

    /* 3. Concurrently poll() STDIN (LEASE/STOP) and worker_out_fd (streaming section chunks). */
    int got_meta = (remote_total == 0);
    while (worker_ok && (remote_done < remote_total || !got_meta)) {
        uint64_t now = now_clock_ns(CLOCK_BOOTTIME);
        if (now >= batch_deadline) {
            uint32_t unreaped = 0;
            (void)reap_worker(c, &unreaped);
            c->consecutive_failures++;
            resp_flags |= PFCS_FLAG_PARTIAL_TIMEOUT | PFCS_FLAG_WORKER_RECYCLED;
            if (unreaped > 0) resp_flags |= PFCS_FLAG_UNREAPED_DESCENDANT;
            for (unsigned s = 1; s <= PFCS_SEC_MAX; ++s) {
                if ((remote_mask & PFCS_SEC_BIT(s)) && !sec_done[s]) {
                    sec_status[s] = PFCS_STATUS_TIMEOUT;
                    sec_bufs[s].len = 0;
                    sec_done[s] = 1;
                }
            }
            worker_ok = 0;
            break;
        }
        int sr = atomic_load(&g_stop_reason);
        if (sr >= 0 && sr != PFCS_EXIT_USER_STOP) {
            uint32_t unreaped = 0;
            (void)reap_worker(c, &unreaped);
            worker_ok = 0;
            break;
        }

        uint64_t rem_ms = (batch_deadline - now + 999999ULL) / 1000000ULL;
        int timeout_ms = (rem_ms > 20ULL) ? 20 : (int)rem_ms;

        struct pollfd pfds[2];
        pfds[0].fd = c->stdin_closed ? -1 : STDIN_FILENO;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd = c->worker_out_fd;
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;

        int pr = poll(pfds, 2, timeout_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        if (pfds[0].revents & (POLLERR | POLLNVAL)) {
            request_stop(PFCS_EXIT_INPUT_EOF);
            worker_ok = 0;
            break;
        }
        if (pfds[0].revents & (POLLIN | POLLHUP)) {
            if (drain_stdin_controls(c, &batch_deadline) != 0) {
                worker_ok = 0;
                break;
            }
        }

        if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            uint8_t tmp[32768];
            int pipe_closed = 0;
            for (;;) {
                ssize_t n = read(c->worker_out_fd, tmp, sizeof(tmp));
                if (n > 0) {
                    if (bbuf_append(&c->inner_buf, tmp, (size_t)n) != 0) {
                        pipe_closed = 1;
                        break;
                    }
                } else if (n == 0) {
                    pipe_closed = 1;
                    break;
                } else if (errno == EINTR) {
                    continue;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else {
                    pipe_closed = 1;
                    break;
                }
            }

            while (c->inner_buf.len >= PFCS_INNER_HEADER_SIZE) {
                uint32_t m_req = pfcs_get_u32(c->inner_buf.data + 0);
                uint32_t m_gen = pfcs_get_u32(c->inner_buf.data + 4);
                uint16_t m_sec = pfcs_get_u16(c->inner_buf.data + 8);
                uint16_t m_kind = pfcs_get_u16(c->inner_buf.data + 10);
                uint32_t m_aux = pfcs_get_u32(c->inner_buf.data + 12);

                size_t data_len = (m_kind == PFCS_INNER_DATA) ? (size_t)m_aux : 0;
                if (data_len > 65536u) {
                    pipe_closed = 1;
                    break;
                }
                if (c->inner_buf.len < PFCS_INNER_HEADER_SIZE + data_len) break;

                if (m_gen == c->worker_gen && m_req == req_id) {
                    if (m_kind == PFCS_INNER_RESET && m_sec >= 1 && m_sec <= PFCS_SEC_MAX) {
                        batch_payload_bytes -= sec_bufs[m_sec].len;
                        sec_bufs[m_sec].len = 0;
                        if (sec_status[m_sec] == PFCS_STATUS_OVERFLOW) sec_status[m_sec] = PFCS_STATUS_IO_ERROR;
                    } else if (m_kind == PFCS_INNER_DATA && m_sec >= 1 && m_sec <= PFCS_SEC_MAX) {
                        if (!sec_done[m_sec] && sec_status[m_sec] != PFCS_STATUS_OVERFLOW) {
                            uint32_t cap = pfcs_section_cap(m_sec);
                            if (sec_bufs[m_sec].len + data_len > cap ||
                                batch_payload_bytes + data_len > PFCS_MAX_PAYLOAD) {
                                batch_payload_bytes -= sec_bufs[m_sec].len;
                                sec_bufs[m_sec].len = 0;
                                sec_status[m_sec] = PFCS_STATUS_OVERFLOW;
                            } else if (bbuf_append(&sec_bufs[m_sec], c->inner_buf.data + PFCS_INNER_HEADER_SIZE, data_len) == 0) {
                                batch_payload_bytes += data_len;
                            } else {
                                sec_status[m_sec] = PFCS_STATUS_IO_ERROR;
                            }
                        }
                    } else if (m_kind == PFCS_INNER_DONE && m_sec >= 1 && m_sec <= PFCS_SEC_MAX) {
                        if ((remote_mask & PFCS_SEC_BIT(m_sec)) && !sec_done[m_sec]) {
                            uint16_t st = (uint16_t)(m_aux & 0xffffu);
                            if (sec_status[m_sec] != PFCS_STATUS_OVERFLOW) {
                                sec_status[m_sec] = st;
                                if (st != PFCS_STATUS_OK) {
                                    batch_payload_bytes -= sec_bufs[m_sec].len;
                                    sec_bufs[m_sec].len = 0;
                                }
                            }
                            if (m_aux & (1u << 16)) used_binder = 1;
                            if (m_aux & (1u << 17)) used_dumpsys = 1;
                            sec_done[m_sec] = 1;
                            remote_done++;
                        }
                    } else if (m_kind == PFCS_INNER_BATCH_META) {
                        parallelism = m_aux ? m_aux : 1;
                        got_meta = 1;
                    }
                }
                bbuf_consume(&c->inner_buf, PFCS_INNER_HEADER_SIZE + data_len);
            }

            if (pipe_closed && (remote_done < remote_total || !got_meta)) {
                uint32_t unreaped = 0;
                (void)reap_worker(c, &unreaped);
                c->consecutive_failures++;
                resp_flags |= PFCS_FLAG_WORKER_RECYCLED;
                if (unreaped > 0) resp_flags |= PFCS_FLAG_UNREAPED_DESCENDANT;
                for (unsigned s = 1; s <= PFCS_SEC_MAX; ++s) {
                    if ((remote_mask & PFCS_SEC_BIT(s)) && !sec_done[s]) {
                        sec_status[s] = PFCS_STATUS_IO_ERROR;
                        sec_bufs[s].len = 0;
                        sec_done[s] = 1;
                    }
                }
                worker_ok = 0;
                break;
            }
        }
    }

    if (worker_ok && remote_total > 0) {
        c->consecutive_failures = 0;
    }

    uint64_t boot_after = now_clock_ns(CLOCK_BOOTTIME);
    uint64_t mono_after = now_clock_ns(CLOCK_MONOTONIC);

    uint32_t backend_id = PFCS_BACKEND_NONE;
    if (used_binder && used_dumpsys) backend_id = PFCS_BACKEND_MIXED_DUAL;
    else if (used_binder) backend_id = PFCS_BACKEND_BINDER_DUAL;
    else if (used_dumpsys) backend_id = PFCS_BACKEND_DUMPSYS_DUAL;

    uint32_t section_count = 0;
    size_t out_len = 48u;
    for (unsigned s = 1; s <= PFCS_SEC_MAX; ++s) {
        if (sec_mask & PFCS_SEC_BIT(s)) {
            section_count++;
            out_len += 8u + sec_bufs[s].len;
        }
    }

    int write_rc = -1;
    if (out_len <= PFCS_MAX_PAYLOAD) {
        uint8_t* resp = (uint8_t*)malloc(out_len);
        if (resp) {
            pfcs_put_u64(resp + 0, boot_before);
            pfcs_put_u64(resp + 8, mono_before);
            pfcs_put_u64(resp + 16, boot_after);
            pfcs_put_u64(resp + 24, mono_after);
            pfcs_put_u32(resp + 32, backend_id);
            pfcs_put_u32(resp + 36, remote_total);
            pfcs_put_u32(resp + 40, parallelism);
            pfcs_put_u32(resp + 44, section_count);

            size_t pos = 48u;
            for (unsigned s = 1; s <= PFCS_SEC_MAX; ++s) {
                if (!(sec_mask & PFCS_SEC_BIT(s))) continue;
                pfcs_put_u16(resp + pos, (uint16_t)s);
                pfcs_put_u16(resp + pos + 2, sec_status[s]);
                pfcs_put_u32(resp + pos + 4, (uint32_t)sec_bufs[s].len);
                pos += 8u;
                if (sec_bufs[s].len > 0) {
                    memcpy(resp + pos, sec_bufs[s].data, sec_bufs[s].len);
                    pos += sec_bufs[s].len;
                }
            }
            write_rc = write_stdout_frame(PFCS_KIND_BATCH_RESP, req_id, active_gen,
                                          resp_flags, resp, (uint32_t)out_len, 0);
            free(resp);
        }
    }

    for (unsigned s = 1; s <= PFCS_SEC_MAX; ++s) bbuf_free(&sec_bufs[s]);

    if (write_rc != 0) {
        request_stop(PFCS_EXIT_OUTPUT_STALLED);
        return -1;
    }
    if ((resp_flags & PFCS_FLAG_UNREAPED_DESCENDANT) || c->consecutive_failures >= 3) {
        request_stop(PFCS_EXIT_WORKER_FAILED);
        return -1;
    }
    if (c->stop_after_batch) {
        request_stop(PFCS_EXIT_USER_STOP);
        return -1;
    }
    return 0;
}

int pfcs_frame_stream_main(int argc, char** argv) {
    controller_t c;
    memset(&c, 0, sizeof(c));
    c.worker_pid = -1;
    c.worker_pgid = -1;
    c.worker_cmd_fd = -1;
    c.worker_out_fd = -1;
    c.backend_mode = PFCS_MODE_AUTO;

    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "--session") == 0 && i + 1 < argc) {
            const char* s = argv[++i];
            if (!valid_session_id(s)) {
                fprintf(stderr, "perfcat-helper: invalid session id\n");
                return 2;
            }
            snprintf(c.session, sizeof(c.session), "%s", s);
        } else if (strcmp(argv[i], "--backend") == 0 && i + 1 < argc) {
            const char* b = argv[++i];
            if (strcmp(b, "auto") == 0) c.backend_mode = PFCS_MODE_AUTO;
            else if (strcmp(b, "binder") == 0) c.backend_mode = PFCS_MODE_BINDER_ONLY;
            else if (strcmp(b, "dumpsys") == 0) c.backend_mode = PFCS_MODE_DUMPSYS_ONLY;
            else {
                fprintf(stderr, "perfcat-helper: invalid backend\n");
                return 2;
            }
        } else {
            fprintf(stderr, "perfcat-helper: unknown frame-stream option\n");
            return 2;
        }
    }
    if (!c.session[0]) {
        fprintf(stderr, "perfcat-helper: missing --session\n");
        return 2;
    }

    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_term_signal);
    signal(SIGINT, on_term_signal);
    signal(SIGHUP, on_term_signal);

    if (set_nonblock(STDIN_FILENO) != 0 || set_nonblock(STDOUT_FILENO) != 0) {
        fprintf(stderr, "perfcat-helper: failed to configure nonblocking pipes\n");
        return 3;
    }

    atomic_store(&g_stop_reason, -1);
    atomic_store(&g_done, 0);
    atomic_store(&g_worker_pgid, 0);
    atomic_store(&g_lease_deadline_ns, now_clock_ns(CLOCK_BOOTTIME) + (uint64_t)PFCS_LEASE_MS * 1000000ULL);

    pthread_t wd_thread;
    int wd_started = (pthread_create(&wd_thread, NULL, watchdog_thread_main, NULL) == 0);

    /* Spawn resident Process B upfront so binder_ready & dumpsys_safe are known for HELLO. */
    (void)spawn_worker(&c, 0);

    /* Send HELLO frame. */
    {
        uint16_t slen = (uint16_t)strlen(c.session);
        uint8_t hello_buf[36u + PFCS_MAX_SESSION_LEN];
        pfcs_put_u64(hello_buf + 0, now_clock_ns(CLOCK_BOOTTIME));
        pfcs_put_u64(hello_buf + 8, now_clock_ns(CLOCK_MONOTONIC));
        pfcs_put_u32(hello_buf + 16, (uint32_t)c.binder_ready);
        pfcs_put_u32(hello_buf + 20, (uint32_t)c.dumpsys_safe);
        pfcs_put_u32(hello_buf + 24, PFCS_LEASE_MS);
        pfcs_put_u32(hello_buf + 28, c.worker_pid > 0 ? (uint32_t)c.worker_pid : 0u);
        pfcs_put_u16(hello_buf + 32, slen);
        pfcs_put_u16(hello_buf + 34, 0);
        memcpy(hello_buf + 36, c.session, slen);
        if (write_stdout_frame(PFCS_KIND_HELLO, 0, c.worker_gen, 0, hello_buf, 36u + slen, 0) != 0) {
            request_stop(PFCS_EXIT_OUTPUT_STALLED);
        }
    }

    while (atomic_load(&g_stop_reason) < 0) {
        /* Process any buffered frames first before blocking in poll(). */
        while (atomic_load(&g_stop_reason) < 0 && c.stdin_buf.len >= PFCS_HEADER_SIZE) {
            pfcs_header_t h;
            int dr = pfcs_decode_header(c.stdin_buf.data, c.stdin_buf.len, &h);
            if (dr < 0) {
                request_stop(PFCS_EXIT_BAD_CONTROL);
                break;
            }
            if (dr == 0 || c.stdin_buf.len < PFCS_HEADER_SIZE + h.payload_len) break;

            uint8_t* copy = NULL;
            if (h.payload_len > 0) {
                copy = (uint8_t*)malloc(h.payload_len);
                if (!copy) { request_stop(PFCS_EXIT_BAD_CONTROL); break; }
                memcpy(copy, c.stdin_buf.data + PFCS_HEADER_SIZE, h.payload_len);
            }
            bbuf_consume(&c.stdin_buf, PFCS_HEADER_SIZE + h.payload_len);

            if (h.kind == PFCS_KIND_BATCH_REQ) {
                (void)run_batch_request(&c, h.request_id, copy, h.payload_len);
            } else if (h.kind == PFCS_KIND_LEASE) {
                (void)handle_control_frame_in_flight(&c, &h, copy, NULL);
            } else if (h.kind == PFCS_KIND_STOP) {
                if (handle_control_frame_in_flight(&c, &h, copy, NULL) == 0) {
                    request_stop(PFCS_EXIT_USER_STOP);
                }
            } else {
                request_stop(PFCS_EXIT_BAD_CONTROL);
            }
            free(copy);
        }
        if (atomic_load(&g_stop_reason) >= 0) break;

        struct pollfd pfds[2];
        nfds_t nfds = 1;
        pfds[0].fd = STDIN_FILENO;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        if (c.worker_out_fd >= 0) {
            pfds[1].fd = c.worker_out_fd;
            pfds[1].events = POLLIN;
            pfds[1].revents = 0;
            nfds = 2;
        }

        int pr = poll(pfds, nfds, 50);
        if (pr < 0) {
            if (errno == EINTR) continue;
            request_stop(PFCS_EXIT_BAD_CONTROL);
            break;
        }
        if (pr == 0) continue;

        if (pfds[0].revents & (POLLERR | POLLNVAL)) {
            request_stop(PFCS_EXIT_INPUT_EOF);
            break;
        }
        if (pfds[0].revents & (POLLIN | POLLHUP)) {
            (void)drain_stdin_controls(&c, NULL);
        }
        if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            uint8_t discard[256];
            ssize_t n = read(c.worker_out_fd, discard, sizeof(discard));
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                uint32_t unreaped = 0;
                (void)reap_worker(&c, &unreaped);
                if (unreaped > 0) request_stop(PFCS_EXIT_WORKER_FAILED);
            }
        }
    }

    uint32_t unreaped = 0;
    (void)reap_worker(&c, &unreaped);
    uint32_t total_unreaped = c.last_unreaped > unreaped ? c.last_unreaped : unreaped;
    int reason = atomic_load(&g_stop_reason);
    if (reason < 0) reason = PFCS_EXIT_USER_STOP;
    if (total_unreaped > 0) reason = PFCS_EXIT_WORKER_FAILED;

    uint8_t exit_buf[16];
    pfcs_put_u64(exit_buf + 0, now_clock_ns(CLOCK_BOOTTIME));
    pfcs_put_u32(exit_buf + 8, (uint32_t)reason);
    pfcs_put_u32(exit_buf + 12, total_unreaped);
    (void)write_stdout_frame(PFCS_KIND_EXIT, 0, c.worker_gen,
                             total_unreaped > 0 ? PFCS_FLAG_UNREAPED_DESCENDANT : 0u,
                             exit_buf, sizeof(exit_buf), 1);

    atomic_store(&g_done, 1);
    if (wd_started) pthread_join(wd_thread, NULL);
    bbuf_free(&c.stdin_buf);
    bbuf_free(&c.inner_buf);
    return (reason == PFCS_EXIT_USER_STOP && total_unreaped == 0) ? 0 : (10 + reason);
}
