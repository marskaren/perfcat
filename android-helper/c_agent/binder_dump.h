#ifndef PERFCAT_BINDER_DUMP_H
#define PERFCAT_BINDER_DUMP_H

#include "pfcs_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Internal B -> A framed chunk message kinds (16-byte LE header). */
enum pfcs_inner_kind {
    PFCS_INNER_DATA = 1,
    PFCS_INNER_DONE = 2,
    PFCS_INNER_RESET = 3,
    PFCS_INNER_BATCH_META = 4,
    PFCS_INNER_READY = 5
};

#define PFCS_INNER_HEADER_SIZE 16u
#define PFCS_WORKER_CMD_HEADER_SIZE 20u

enum pfcs_worker_backend_mode {
    PFCS_MODE_AUTO = 0,
    PFCS_MODE_BINDER_ONLY = 1,
    PFCS_MODE_DUMPSYS_ONLY = 2
};

/*
 * Verify Linux cross-execve PR_SET_PDEATHSIG preservation preconditions for
 * /system/bin/dumpsys:
 *   1. Regular file without S_ISUID and without S_ISGID
 *   2. Extended attribute "security.capability" absent or empty
 * Returns 1 ONLY when all conditions are proven safe, 0 otherwise.
 */
int pfcs_check_dumpsys_pdeathsig_safe(const char* path);

/*
 * Resident Process B entry point. Never returns (terminates via _exit).
 * Reads batch requests from cmd_read_fd and streams framed chunks to out_write_fd.
 */
void pfcs_run_binder_worker(int cmd_read_fd, int out_write_fd, uint32_t worker_gen, int backend_mode);

#ifdef __cplusplus
}
#endif

#endif
