/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef GLBX_DATAPLANE_POOL_H
#define GLBX_DATAPLANE_POOL_H

#include "ogs-core.h"

#include <errno.h>
#include <pthread.h>
#include <unistd.h>

#define GLBX_DP_MAX_WORKERS 32

/*
 * Forwarding threads and the barrier that lets the control owner change the
 * state they read. The owner sets paused and waits until no worker has an
 * announced batch. A worker announces its batch before rechecking paused, so
 * a batch and an owner update never overlap. Only the control owner calls the
 * pool functions. Workers use the inline helpers.
 */
typedef struct glbx_dp_thread_s {
    bool active __attribute__((aligned(64)));
    bool started;
    pthread_t thread;
} glbx_dp_thread_t;

typedef struct glbx_dp_pool_s {
    glbx_dp_thread_t threads[GLBX_DP_MAX_WORKERS];
    unsigned int count;
    /* A worker asks the owner to drain its rings. */
    int notify;
    /* Stays readable until every worker has exited. */
    int shutdown;
    bool stopped, paused;
} glbx_dp_pool_t;

#define GLBX_DP_POOL_INITIALIZER {.notify = -1, .shutdown = -1}

static inline void glbx_dp_signal(int fd)
{
    const uint64_t one = 1;
    ssize_t written;

    do {
        written = write(fd, &one, sizeof(one));
    } while (written < 0 && errno == EINTR);
}

/* Wake the owner's poll on pool->notify. */
static inline void glbx_dp_kick(glbx_dp_pool_t *pool)
{
    glbx_dp_signal(pool->notify);
}

static inline bool glbx_dp_stopped(glbx_dp_pool_t *pool)
{
    return __atomic_load_n(&pool->stopped, __ATOMIC_ACQUIRE);
}

static inline bool glbx_dp_paused(glbx_dp_pool_t *pool)
{
    return __atomic_load_n(&pool->paused, __ATOMIC_SEQ_CST);
}

/* A writer may pass between the first paused check and announcing a batch.
 * Returns false, with nothing announced, if the owner is updating. */
static inline bool glbx_dp_batch_begin(glbx_dp_pool_t *pool, unsigned int id)
{
    __atomic_store_n(&pool->threads[id].active, true, __ATOMIC_SEQ_CST);
    if (glbx_dp_paused(pool)) {
        __atomic_store_n(&pool->threads[id].active, false, __ATOMIC_SEQ_CST);
        return false;
    }
    return true;
}

static inline void glbx_dp_batch_end(glbx_dp_pool_t *pool, unsigned int id)
{
    __atomic_store_n(&pool->threads[id].active, false, __ATOMIC_SEQ_CST);
}

/* Short sleep for a paused worker or one waiting for its rings to drain. */
void glbx_dp_idle(void);

/* Create the eventfds. The pool starts paused. */
int glbx_dp_pool_open(glbx_dp_pool_t *pool);
/* Start worker id with pthread name "<prefix>-<id>", pinned when cpu >= 0. */
int glbx_dp_pool_spawn(glbx_dp_pool_t *pool, unsigned int id,
        const char *prefix, int cpu, void *(*main)(void *), void *arg);
/* Stop and join every started worker. The pool can then be drained. */
void glbx_dp_pool_stop(glbx_dp_pool_t *pool);
void glbx_dp_pool_close(glbx_dp_pool_t *pool);

/* Wait until no worker has an announced batch. Workers stay idle until
 * glbx_dp_resume(). */
void glbx_dp_pause(glbx_dp_pool_t *pool);
void glbx_dp_resume(glbx_dp_pool_t *pool);

/*
 * Choose the worker count. Explicit CPUs must be in the effective affinity.
 * Without a count, use one worker per listed CPU, or up to four leaving one
 * CPU for control. Returns the count or OGS_ERROR. The name prefixes logs.
 */
int glbx_dp_worker_count(unsigned int *workers, const unsigned int *cpus,
        unsigned int cpu_count, const char *name);

#endif
