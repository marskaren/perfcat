#define _GNU_SOURCE
#include "binder_dump.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

extern char** environ;

typedef struct AIBinder AIBinder;
typedef int32_t binder_status_t;
typedef AIBinder* (*pfcs_fn_check_service)(const char* instance);
typedef binder_status_t (*pfcs_fn_dump)(AIBinder* binder, int fd, const char** args, uint32_t num_args);
typedef void (*pfcs_fn_inc_strong)(AIBinder* binder);
typedef void (*pfcs_fn_dec_strong)(AIBinder* binder);
typedef int (*pfcs_fn_is_alive)(const AIBinder* binder);

#define PFCS_STATUS_DEAD_OBJECT_VAL (-32)
#ifndef PFCS_DUMPSYS_PATH
#define PFCS_DUMPSYS_PATH "/system/bin/dumpsys"
#endif
#ifndef PFCS_BINDER_LIB_NAME
#define PFCS_BINDER_LIB_NAME "libbinder_ndk.so"
#endif

enum svc_slot {
    SVC_SF = 0,
    SVC_WM = 1,
    SVC_ACT = 2,
    SVC_PWR = 3,
    SVC_PKG = 4,
    SVC_COUNT = 5
};

static const char* const k_svc_names[SVC_COUNT] = {
    "SurfaceFlinger",
    "window",
    "activity",
    "power",
    "package"
};

#define PFCS_MAX_POOL_SLOTS 3u

struct worker_ctx;

typedef struct slot_reader {
    pthread_mutex_t mu;
    pthread_cond_t cv_start;
    pthread_cond_t cv_done;
    pthread_t thread;
    int started;
    int shutdown;
    int active;
    struct worker_ctx* ctx;
    int read_fd;
    uint32_t req_id;
    uint16_t sec_id;
    uint32_t cap;
    uint32_t total;
    int overflow;
    int io_err;
} slot_reader_t;

typedef struct worker_ctx {
    int out_fd;
    uint32_t worker_gen;
    int backend_mode;
    int binder_ready;
    int dumpsys_safe;
    void* binder_lib;
    pfcs_fn_check_service fn_check;
    pfcs_fn_dump fn_dump;
    pfcs_fn_inc_strong fn_inc;
    pfcs_fn_dec_strong fn_dec;
    pfcs_fn_is_alive fn_alive;
    pthread_mutex_t svc_mu;
    AIBinder* services[SVC_COUNT];
    pthread_mutex_t out_mu;
    int out_broken;
    slot_reader_t readers[PFCS_MAX_POOL_SLOTS];
} worker_ctx_t;

int pfcs_check_dumpsys_pdeathsig_safe(const char* path) {
    if (!path || !path[0]) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (!S_ISREG(st.st_mode)) return 0;
    if ((st.st_mode & (S_ISUID | S_ISGID)) != 0) return 0;

    uint8_t cap_buf[64];
    errno = 0;
    ssize_t xr = getxattr(path, "security.capability", cap_buf, sizeof(cap_buf));
    if (xr == 0) return 1;
    if (xr < 0) {
        if (errno == ENODATA) return 1;
#ifdef ENOATTR
        if (errno == ENOATTR) return 1;
#endif
    }
    return 0;
}

static int write_all_fd(int fd, const uint8_t* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n > 0) {
            off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    return 0;
}

static int read_exact_fd(int fd, uint8_t* dst, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, dst + off, len - off);
        if (n > 0) {
            off += (size_t)n;
        } else if (n == 0) {
            return 0;
        } else if (errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    return 1;
}

static int send_inner_msg(worker_ctx_t* ctx, uint32_t req_id, uint16_t sec_id,
                          uint16_t kind, uint32_t aux, const uint8_t* data, size_t len) {
    uint8_t hdr[PFCS_INNER_HEADER_SIZE];
    pfcs_put_u32(hdr + 0, req_id);
    pfcs_put_u32(hdr + 4, ctx->worker_gen);
    pfcs_put_u16(hdr + 8, sec_id);
    pfcs_put_u16(hdr + 10, kind);
    pfcs_put_u32(hdr + 12, aux);

    pthread_mutex_lock(&ctx->out_mu);
    if (ctx->out_broken) {
        pthread_mutex_unlock(&ctx->out_mu);
        return -1;
    }
    int rc = write_all_fd(ctx->out_fd, hdr, sizeof(hdr));
    if (rc == 0 && data && len > 0) {
        rc = write_all_fd(ctx->out_fd, data, len);
    }
    if (rc != 0) ctx->out_broken = 1;
    pthread_mutex_unlock(&ctx->out_mu);
    return rc;
}

static void init_binder(worker_ctx_t* ctx) {
    if (ctx->backend_mode == PFCS_MODE_DUMPSYS_ONLY) {
        ctx->binder_ready = 0;
        return;
    }
    ctx->binder_lib = dlopen(PFCS_BINDER_LIB_NAME, RTLD_NOW);
    if (!ctx->binder_lib) {
        ctx->binder_ready = 0;
        return;
    }
    void* s_check = dlsym(ctx->binder_lib, "AServiceManager_checkService");
    void* s_dump = dlsym(ctx->binder_lib, "AIBinder_dump");
    void* s_inc = dlsym(ctx->binder_lib, "AIBinder_incStrong");
    void* s_dec = dlsym(ctx->binder_lib, "AIBinder_decStrong");
    void* s_alive = dlsym(ctx->binder_lib, "AIBinder_isAlive");
    if (!s_check || !s_dump || !s_inc || !s_dec) {
        dlclose(ctx->binder_lib);
        ctx->binder_lib = NULL;
        ctx->binder_ready = 0;
        return;
    }
    memcpy(&ctx->fn_check, &s_check, sizeof(ctx->fn_check));
    memcpy(&ctx->fn_dump, &s_dump, sizeof(ctx->fn_dump));
    memcpy(&ctx->fn_inc, &s_inc, sizeof(ctx->fn_inc));
    memcpy(&ctx->fn_dec, &s_dec, sizeof(ctx->fn_dec));
    if (s_alive) memcpy(&ctx->fn_alive, &s_alive, sizeof(ctx->fn_alive));

    int found_any = 0;
    for (int i = 0; i < SVC_COUNT; ++i) {
        ctx->services[i] = ctx->fn_check(k_svc_names[i]);
        if (ctx->services[i]) found_any = 1;
    }
    ctx->binder_ready = found_any;
}

static AIBinder* acquire_service(worker_ctx_t* ctx, int slot) {
    if (!ctx->binder_ready || slot < 0 || slot >= SVC_COUNT) return NULL;
    pthread_mutex_lock(&ctx->svc_mu);
    AIBinder* h = ctx->services[slot];
    if (h && ctx->fn_alive && !ctx->fn_alive(h)) {
        ctx->fn_dec(h);
        ctx->services[slot] = NULL;
        h = NULL;
    }
    if (!h) {
        h = ctx->fn_check(k_svc_names[slot]);
        ctx->services[slot] = h;
    }
    if (h) ctx->fn_inc(h);
    pthread_mutex_unlock(&ctx->svc_mu);
    return h;
}

static void invalidate_service(worker_ctx_t* ctx, int slot, AIBinder* bad) {
    if (slot < 0 || slot >= SVC_COUNT || !bad) return;
    pthread_mutex_lock(&ctx->svc_mu);
    if (ctx->services[slot] == bad) {
        ctx->fn_dec(ctx->services[slot]);
        ctx->services[slot] = NULL;
    }
    pthread_mutex_unlock(&ctx->svc_mu);
}

static void release_service(worker_ctx_t* ctx, AIBinder* h) {
    if (h && ctx->fn_dec) ctx->fn_dec(h);
}

typedef struct reader_arg {
    worker_ctx_t* ctx;
    int read_fd;
    uint32_t req_id;
    uint16_t sec_id;
    uint32_t cap;
    uint32_t total;
    int overflow;
    int io_err;
} reader_arg_t;

static void drain_pipe_to_inner(worker_ctx_t* ctx, int read_fd, uint32_t req_id, uint16_t sec_id,
                                uint32_t cap, uint32_t* out_total, int* out_overflow, int* out_io_err) {
    uint8_t buf[32768];
    uint32_t total = 0;
    int overflow = 0;
    int io_err = 0;
    for (;;) {
        ssize_t n = read(read_fd, buf, sizeof(buf));
        if (n > 0) {
            if (total + (uint32_t)n > cap) {
                overflow = 1;
                break;
            }
            if (send_inner_msg(ctx, req_id, sec_id, PFCS_INNER_DATA,
                               (uint32_t)n, buf, (size_t)n) != 0) {
                io_err = 1;
                break;
            }
            total += (uint32_t)n;
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            io_err = 1;
            break;
        }
    }
    close(read_fd);
    *out_total = total;
    *out_overflow = overflow;
    *out_io_err = io_err;
}

static void* binder_pipe_reader(void* raw) {
    reader_arg_t* ra = (reader_arg_t*)raw;
    drain_pipe_to_inner(ra->ctx, ra->read_fd, ra->req_id, ra->sec_id, ra->cap,
                        &ra->total, &ra->overflow, &ra->io_err);
    return NULL;
}

static void* persistent_reader_main(void* raw) {
    slot_reader_t* sr = (slot_reader_t*)raw;
    for (;;) {
        pthread_mutex_lock(&sr->mu);
        while (!sr->active && !sr->shutdown) {
            pthread_cond_wait(&sr->cv_start, &sr->mu);
        }
        if (!sr->active && sr->shutdown) {
            pthread_mutex_unlock(&sr->mu);
            break;
        }
        worker_ctx_t* ctx = sr->ctx;
        int read_fd = sr->read_fd;
        uint32_t req_id = sr->req_id;
        uint16_t sec_id = sr->sec_id;
        uint32_t cap = sr->cap;
        pthread_mutex_unlock(&sr->mu);

        uint32_t total = 0;
        int overflow = 0;
        int io_err = 0;
        drain_pipe_to_inner(ctx, read_fd, req_id, sec_id, cap, &total, &overflow, &io_err);

        pthread_mutex_lock(&sr->mu);
        sr->total = total;
        sr->overflow = overflow;
        sr->io_err = io_err;
        sr->read_fd = -1;
        sr->active = 0;
        pthread_cond_signal(&sr->cv_done);
        pthread_mutex_unlock(&sr->mu);
    }
    return NULL;
}

static void init_slot_readers(worker_ctx_t* ctx) {
    pthread_attr_t attr;
    int has_attr = (pthread_attr_init(&attr) == 0);
    if (has_attr) {
        (void)pthread_attr_setstacksize(&attr, 128u * 1024u);
    }
    for (size_t i = 0; i < PFCS_MAX_POOL_SLOTS; ++i) {
        slot_reader_t* sr = &ctx->readers[i];
        memset(sr, 0, sizeof(*sr));
        sr->ctx = ctx;
        sr->read_fd = -1;
        pthread_mutex_init(&sr->mu, NULL);
        pthread_cond_init(&sr->cv_start, NULL);
        pthread_cond_init(&sr->cv_done, NULL);
        if (pthread_create(&sr->thread, has_attr ? &attr : NULL, persistent_reader_main, sr) == 0) {
            sr->started = 1;
        }
    }
    if (has_attr) pthread_attr_destroy(&attr);
}

static void stop_slot_readers(worker_ctx_t* ctx) {
    for (size_t i = 0; i < PFCS_MAX_POOL_SLOTS; ++i) {
        slot_reader_t* sr = &ctx->readers[i];
        if (sr->started) {
            pthread_mutex_lock(&sr->mu);
            sr->shutdown = 1;
            pthread_cond_signal(&sr->cv_start);
            pthread_mutex_unlock(&sr->mu);
            pthread_join(sr->thread, NULL);
            sr->started = 0;
        }
        pthread_cond_destroy(&sr->cv_done);
        pthread_cond_destroy(&sr->cv_start);
        pthread_mutex_destroy(&sr->mu);
    }
}

static uint16_t dump_via_binder_once(worker_ctx_t* ctx, size_t slot_idx, uint32_t req_id, uint16_t sec_id,
                                     int svc_slot, const char* const* args, uint32_t nargs,
                                     int* out_dead) {
    *out_dead = 0;
    AIBinder* h = acquire_service(ctx, svc_slot);
    if (!h) {
        *out_dead = 1;
        return PFCS_STATUS_BINDER_ERROR;
    }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) {
        release_service(ctx, h);
        return PFCS_STATUS_IO_ERROR;
    }
    uint32_t cap = pfcs_section_cap(sec_id);
    int overflow = 0;
    int io_err = 0;
    const char* dump_args[2] = { nargs > 0 ? args[0] : NULL, nargs > 1 ? args[1] : NULL };
    binder_status_t st = -1;

    slot_reader_t* sr = (slot_idx < PFCS_MAX_POOL_SLOTS) ? &ctx->readers[slot_idx] : NULL;
    if (sr && sr->started) {
        pthread_mutex_lock(&sr->mu);
        sr->read_fd = fds[0];
        sr->req_id = req_id;
        sr->sec_id = sec_id;
        sr->cap = cap;
        sr->total = 0;
        sr->overflow = 0;
        sr->io_err = 0;
        sr->active = 1;
        pthread_cond_signal(&sr->cv_start);
        pthread_mutex_unlock(&sr->mu);

        st = ctx->fn_dump(h, fds[1], nargs ? dump_args : NULL, nargs);
        close(fds[1]);

        pthread_mutex_lock(&sr->mu);
        while (sr->active) {
            pthread_cond_wait(&sr->cv_done, &sr->mu);
        }
        overflow = sr->overflow;
        io_err = sr->io_err;
        pthread_mutex_unlock(&sr->mu);
    } else {
        reader_arg_t ra;
        memset(&ra, 0, sizeof(ra));
        ra.ctx = ctx;
        ra.read_fd = fds[0];
        ra.req_id = req_id;
        ra.sec_id = sec_id;
        ra.cap = cap;

        pthread_t th;
        if (pthread_create(&th, NULL, binder_pipe_reader, &ra) != 0) {
            close(fds[0]);
            close(fds[1]);
            release_service(ctx, h);
            return PFCS_STATUS_IO_ERROR;
        }
        st = ctx->fn_dump(h, fds[1], nargs ? dump_args : NULL, nargs);
        close(fds[1]);
        pthread_join(th, NULL);
        overflow = ra.overflow;
        io_err = ra.io_err;
    }

    int alive = ctx->fn_alive ? ctx->fn_alive(h) : 1;
    if (st == PFCS_STATUS_DEAD_OBJECT_VAL || !alive) {
        invalidate_service(ctx, svc_slot, h);
        *out_dead = 1;
    }
    release_service(ctx, h);

    if (overflow) return PFCS_STATUS_OVERFLOW;
    if (io_err) return PFCS_STATUS_IO_ERROR;
    if (st == 0) return PFCS_STATUS_OK;
    if (st == -EACCES || st == -EPERM) return PFCS_STATUS_PERMISSION_DENIED;
    return PFCS_STATUS_BINDER_ERROR;
}

static uint16_t dump_via_dumpsys(worker_ctx_t* ctx, uint32_t req_id, uint16_t sec_id,
                                 const char* svc_name, const char* const* args, uint32_t nargs) {
    if (!ctx->dumpsys_safe) return PFCS_STATUS_FALLBACK_UNAVAILABLE;

    char* argv[10];
    uint32_t k = 0;
    argv[k++] = (char*)PFCS_DUMPSYS_PATH;
    argv[k++] = (char*)"-t";
    argv[k++] = (char*)"1";
    argv[k++] = (char*)svc_name;
    for (uint32_t i = 0; i < nargs && k < 9; ++i) {
        argv[k++] = (char*)args[i];
    }
    argv[k] = NULL;

    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return PFCS_STATUS_IO_ERROR;

    pid_t pid_b = getpid();
    pid_t pgid_b = getpgrp();
    pid_t child = fork();
    if (child < 0) {
        close(fds[0]);
        close(fds[1]);
        return PFCS_STATUS_IO_ERROR;
    }
    if (child == 0) {
        /* Async-signal-safe only between fork() and execve(). */
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) _exit(127);
        if (getppid() != pid_b) _exit(127);
        (void)setpgid(0, pgid_b);
        if (fds[1] == STDOUT_FILENO) {
            if (fcntl(STDOUT_FILENO, F_SETFD, 0) < 0) _exit(127);
        } else {
            if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(127);
            close(fds[1]);
        }
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        if (fds[0] != STDOUT_FILENO) close(fds[0]);
        execve(PFCS_DUMPSYS_PATH, argv, environ);
        _exit(127);
    }

    (void)setpgid(child, pgid_b);
    close(fds[1]);

    uint32_t cap = pfcs_section_cap(sec_id);
    uint32_t total = 0;
    int overflow = 0;
    int io_err = 0;
    uint8_t buf[16384];
    for (;;) {
        ssize_t n = read(fds[0], buf, sizeof(buf));
        if (n > 0) {
            if (total + (uint32_t)n > cap) {
                overflow = 1;
                break;
            }
            if (send_inner_msg(ctx, req_id, sec_id, PFCS_INNER_DATA,
                               (uint32_t)n, buf, (size_t)n) != 0) {
                io_err = 1;
                break;
            }
            total += (uint32_t)n;
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            io_err = 1;
            break;
        }
    }
    close(fds[0]);
    if (overflow || io_err) kill(child, SIGKILL);

    int wstatus = 0;
    while (waitpid(child, &wstatus, 0) < 0 && errno == EINTR) {}

    if (overflow) return PFCS_STATUS_OVERFLOW;
    if (io_err) return PFCS_STATUS_IO_ERROR;
    if (WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) return PFCS_STATUS_OK;
    return PFCS_STATUS_IO_ERROR;
}

typedef struct section_job {
    uint16_t sec_id;
    int svc_slot;
    const char* args[2];
    uint32_t nargs;
} section_job_t;

typedef struct batch_pool {
    worker_ctx_t* ctx;
    uint32_t req_id;
    section_job_t jobs[PFCS_SEC_MAX];
    size_t count;
    size_t next;
    unsigned active;
    unsigned peak;
    pthread_mutex_t mu;
    pthread_cond_t cv_work;
    pthread_cond_t cv_done;
    uint64_t batch_seq;
    unsigned workers_remaining;
    int shutdown;
    pthread_t threads[PFCS_MAX_POOL_SLOTS - 1u];
    size_t spawned;
} batch_pool_t;

typedef struct pool_worker_arg {
    batch_pool_t* pool;
    size_t slot_idx;
} pool_worker_arg_t;

static void execute_section_job(worker_ctx_t* ctx, size_t slot_idx, uint32_t req_id, const section_job_t* job) {
    uint16_t status = PFCS_STATUS_IO_ERROR;
    uint32_t used_flags = 0;

    if (ctx->binder_ready && ctx->backend_mode != PFCS_MODE_DUMPSYS_ONLY) {
        int dead = 0;
        status = dump_via_binder_once(ctx, slot_idx, req_id, job->sec_id, job->svc_slot, job->args, job->nargs, &dead);
        if (status != PFCS_STATUS_OK && dead) {
            /* Refresh DEAD_OBJECT handle and retry once after resetting partial bytes. */
            if (send_inner_msg(ctx, req_id, job->sec_id, PFCS_INNER_RESET, 0, NULL, 0) == 0) {
                int dead2 = 0;
                status = dump_via_binder_once(ctx, slot_idx, req_id, job->sec_id, job->svc_slot, job->args, job->nargs, &dead2);
            }
        }
        if (status == PFCS_STATUS_OK) {
            used_flags = (1u << 16);
        }
    }

    if (status != PFCS_STATUS_OK && status != PFCS_STATUS_OVERFLOW &&
        status != PFCS_STATUS_PERMISSION_DENIED &&
        ctx->backend_mode != PFCS_MODE_BINDER_ONLY) {
        if (send_inner_msg(ctx, req_id, job->sec_id, PFCS_INNER_RESET, 0, NULL, 0) == 0) {
            uint16_t fb = dump_via_dumpsys(ctx, req_id, job->sec_id, k_svc_names[job->svc_slot],
                                           job->args, job->nargs);
            status = fb;
            if (fb == PFCS_STATUS_OK) used_flags = (1u << 17);
        }
    }

    uint32_t aux = (uint32_t)status | used_flags;
    (void)send_inner_msg(ctx, req_id, job->sec_id, PFCS_INNER_DONE, aux, NULL, 0);
}

static void run_pool_slot(batch_pool_t* pool, size_t slot_idx) {
    for (;;) {
        pthread_mutex_lock(&pool->mu);
        if (pool->next >= pool->count) {
            pthread_mutex_unlock(&pool->mu);
            break;
        }
        size_t idx = pool->next++;
        pool->active++;
        if (pool->active > pool->peak) pool->peak = pool->active;
        uint32_t req_id = pool->req_id;
        section_job_t job = pool->jobs[idx];
        pthread_mutex_unlock(&pool->mu);

        execute_section_job(pool->ctx, slot_idx, req_id, &job);

        pthread_mutex_lock(&pool->mu);
        pool->active--;
        pthread_mutex_unlock(&pool->mu);
    }
}

static void* persistent_pool_worker_main(void* raw) {
    pool_worker_arg_t* arg = (pool_worker_arg_t*)raw;
    batch_pool_t* pool = arg->pool;
    size_t slot_idx = arg->slot_idx;
    uint64_t seen_seq = 0;

    for (;;) {
        pthread_mutex_lock(&pool->mu);
        while (pool->batch_seq == seen_seq && !pool->shutdown) {
            pthread_cond_wait(&pool->cv_work, &pool->mu);
        }
        if (pool->shutdown && pool->batch_seq == seen_seq) {
            pthread_mutex_unlock(&pool->mu);
            break;
        }
        seen_seq = pool->batch_seq;
        pthread_mutex_unlock(&pool->mu);

        run_pool_slot(pool, slot_idx);

        pthread_mutex_lock(&pool->mu);
        if (pool->workers_remaining > 0) {
            pool->workers_remaining--;
            if (pool->workers_remaining == 0) {
                pthread_cond_signal(&pool->cv_done);
            }
        }
        pthread_mutex_unlock(&pool->mu);
    }
    return NULL;
}

static size_t build_jobs(uint32_t mask, const char* latency_layer, const char* window_filter,
                         section_job_t out[PFCS_SEC_MAX]) {
    /* Schedule longest / system_server-heavy section first alongside independent daemons
       (SurfaceFlinger & Power) so the 3-thread pool overlaps maximal wall time. */
    size_t n = 0;
    if (mask & PFCS_SEC_BIT(PFCS_SEC_WINDOWS)) {
        out[n].sec_id = PFCS_SEC_WINDOWS;
        out[n].svc_slot = SVC_WM;
        out[n].args[0] = (window_filter && window_filter[0]) ? window_filter : "windows";
        out[n].args[1] = NULL;
        out[n].nargs = 1;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_SF_PROTO)) {
        out[n].sec_id = PFCS_SEC_SF_PROTO;
        out[n].svc_slot = SVC_SF;
        out[n].args[0] = "--proto";
        out[n].args[1] = NULL;
        out[n].nargs = 1;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_POWER_PROTO)) {
        out[n].sec_id = PFCS_SEC_POWER_PROTO;
        out[n].svc_slot = SVC_PWR;
        out[n].args[0] = "--proto";
        out[n].args[1] = NULL;
        out[n].nargs = 1;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_LAYERS)) {
        out[n].sec_id = PFCS_SEC_LAYERS;
        out[n].svc_slot = SVC_SF;
        out[n].args[0] = "--list";
        out[n].args[1] = NULL;
        out[n].nargs = 1;
        n++;
    }
    if ((mask & PFCS_SEC_BIT(PFCS_SEC_LATENCY)) && latency_layer && latency_layer[0]) {
        out[n].sec_id = PFCS_SEC_LATENCY;
        out[n].svc_slot = SVC_SF;
        out[n].args[0] = "--latency";
        out[n].args[1] = latency_layer;
        out[n].nargs = 2;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_ACTIVITY)) {
        out[n].sec_id = PFCS_SEC_ACTIVITY;
        out[n].svc_slot = SVC_ACT;
        out[n].args[0] = "activities";
        out[n].args[1] = NULL;
        out[n].nargs = 1;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_WM_PROTO)) {
        out[n].sec_id = PFCS_SEC_WM_PROTO;
        out[n].svc_slot = SVC_WM;
        out[n].args[0] = "--proto";
        out[n].args[1] = NULL;
        out[n].nargs = 1;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_METADATA)) {
        out[n].sec_id = PFCS_SEC_METADATA;
        out[n].svc_slot = SVC_SF;
        out[n].args[0] = NULL;
        out[n].args[1] = NULL;
        out[n].nargs = 0;
        n++;
    }
    if (mask & PFCS_SEC_BIT(PFCS_SEC_POWER_TEXT)) {
        out[n].sec_id = PFCS_SEC_POWER_TEXT;
        out[n].svc_slot = SVC_PWR;
        out[n].args[0] = NULL;
        out[n].args[1] = NULL;
        out[n].nargs = 0;
        n++;
    }
    return n;
}

void pfcs_run_binder_worker(int cmd_read_fd, int out_write_fd, uint32_t worker_gen, int backend_mode) {
    signal(SIGPIPE, SIG_IGN);

    worker_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.out_fd = out_write_fd;
    ctx.worker_gen = worker_gen;
    ctx.backend_mode = backend_mode;
    pthread_mutex_init(&ctx.svc_mu, NULL);
    pthread_mutex_init(&ctx.out_mu, NULL);

    ctx.dumpsys_safe = pfcs_check_dumpsys_pdeathsig_safe(PFCS_DUMPSYS_PATH);
    init_binder(&ctx);
    init_slot_readers(&ctx);

    batch_pool_t pool;
    memset(&pool, 0, sizeof(pool));
    pool.ctx = &ctx;
    pthread_mutex_init(&pool.mu, NULL);
    pthread_cond_init(&pool.cv_work, NULL);
    pthread_cond_init(&pool.cv_done, NULL);

    pool_worker_arg_t worker_args[PFCS_MAX_POOL_SLOTS - 1u];
    {
        pthread_attr_t attr;
        int has_attr = (pthread_attr_init(&attr) == 0);
        if (has_attr) {
            (void)pthread_attr_setstacksize(&attr, 256u * 1024u);
        }
        for (size_t i = 0; i < PFCS_MAX_POOL_SLOTS - 1u; ++i) {
            worker_args[i].pool = &pool;
            worker_args[i].slot_idx = i + 1u;
            if (pthread_create(&pool.threads[pool.spawned], has_attr ? &attr : NULL,
                               persistent_pool_worker_main, &worker_args[i]) == 0) {
                pool.spawned++;
            }
        }
        if (has_attr) pthread_attr_destroy(&attr);
    }

    uint32_t ready_bits = (ctx.binder_ready ? 1u : 0u) | (ctx.dumpsys_safe ? 2u : 0u);
    if (send_inner_msg(&ctx, 0, 0, PFCS_INNER_READY, ready_bits, NULL, 0) != 0) {
        _exit(1);
    }

    uint8_t cmd_hdr[PFCS_WORKER_CMD_HEADER_SIZE];
    char layer_buf[PFCS_MAX_LATENCY_LAYER + 1];
    char filter_buf[PFCS_MAX_WINDOW_FILTER + 1];

    for (;;) {
        int r = read_exact_fd(cmd_read_fd, cmd_hdr, sizeof(cmd_hdr));
        if (r <= 0) break;

        uint32_t req_id = pfcs_get_u32(cmd_hdr + 0);
        uint32_t cmd_gen = pfcs_get_u32(cmd_hdr + 4);
        uint32_t sec_mask = pfcs_get_u32(cmd_hdr + 8);
        /* uint32_t deadline_ms = pfcs_get_u32(cmd_hdr + 12); */
        uint16_t layer_len = pfcs_get_u16(cmd_hdr + 16);
        uint16_t filter_len = pfcs_get_u16(cmd_hdr + 18);

        if (layer_len > PFCS_MAX_LATENCY_LAYER || filter_len > PFCS_MAX_WINDOW_FILTER) break;
        if (layer_len > 0) {
            if (read_exact_fd(cmd_read_fd, (uint8_t*)layer_buf, layer_len) <= 0) break;
        }
        layer_buf[layer_len] = '\0';
        if (filter_len > 0) {
            if (read_exact_fd(cmd_read_fd, (uint8_t*)filter_buf, filter_len) <= 0) break;
        }
        filter_buf[filter_len] = '\0';
        if (cmd_gen != worker_gen) continue;

        section_job_t jobs[PFCS_SEC_MAX];
        size_t job_count = build_jobs(sec_mask, layer_buf, filter_buf, jobs);
        unsigned peak = 1;

        if (job_count == 1) {
            peak = 1;
            execute_section_job(&ctx, 0, req_id, &jobs[0]);
        } else if (job_count > 1) {
            pthread_mutex_lock(&pool.mu);
            pool.req_id = req_id;
            memcpy(pool.jobs, jobs, job_count * sizeof(section_job_t));
            pool.count = job_count;
            pool.next = 0;
            pool.active = 0;
            pool.peak = 0;
            pool.workers_remaining = (unsigned)pool.spawned;
            pool.batch_seq++;
            if (pool.spawned > 0) {
                pthread_cond_broadcast(&pool.cv_work);
            }
            pthread_mutex_unlock(&pool.mu);

            run_pool_slot(&pool, 0);

            pthread_mutex_lock(&pool.mu);
            while (pool.workers_remaining > 0) {
                pthread_cond_wait(&pool.cv_done, &pool.mu);
            }
            peak = pool.peak ? pool.peak : 1u;
            pthread_mutex_unlock(&pool.mu);
        }

        if (send_inner_msg(&ctx, req_id, 0, PFCS_INNER_BATCH_META, peak, NULL, 0) != 0) break;
        if (ctx.out_broken) break;
    }

    pthread_mutex_lock(&pool.mu);
    pool.shutdown = 1;
    pthread_cond_broadcast(&pool.cv_work);
    pthread_mutex_unlock(&pool.mu);
    for (size_t i = 0; i < pool.spawned; ++i) {
        pthread_join(pool.threads[i], NULL);
    }
    pthread_cond_destroy(&pool.cv_done);
    pthread_cond_destroy(&pool.cv_work);
    pthread_mutex_destroy(&pool.mu);
    stop_slot_readers(&ctx);

    for (int i = 0; i < SVC_COUNT; ++i) {
        if (ctx.services[i] && ctx.fn_dec) ctx.fn_dec(ctx.services[i]);
    }
    if (ctx.binder_lib) dlclose(ctx.binder_lib);
    pthread_mutex_destroy(&ctx.svc_mu);
    pthread_mutex_destroy(&ctx.out_mu);
    close(cmd_read_fd);
    close(out_write_fd);
    _exit(0);
}
