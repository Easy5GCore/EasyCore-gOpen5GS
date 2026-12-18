/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(GLBX_DP_INSIDE) && !defined(GLBX_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef GLBX_DATAPLANE_POOL_H
#define GLBX_DATAPLANE_POOL_H

#include "ogs-core.h"
#include "dataplane-limits.h"

#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Forwarding threads and the barrier that lets the control owner change the
 * state they read. The owner sets paused and waits until no worker has an
 * announced batch. A worker announces its batch before rechecking paused, so
 * a batch and an owner update never overlap. Only the control owner calls the
 * pool functions. Workers use the inline helpers and glbx_dp_kick().
 */
typedef struct glbx_dp_thread_s {
    bool active __attribute__((aligned(GLBX_DP_CACHE_LINE)));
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

/* Worker: wake the owner's poll on pool->notify. */
void glbx_dp_kick(glbx_dp_pool_t *pool);
/* Owner: consume the kicks pending on pool->notify. False when reading
 * the eventfd failed. */
bool glbx_dp_clear_kicks(glbx_dp_pool_t *pool);

static inline bool glbx_dp_stopped(glbx_dp_pool_t *pool)
{
    return __atomic_load_n(&pool->stopped, __ATOMIC_ACQUIRE);
}

static inline bool glbx_dp_paused(glbx_dp_pool_t *pool)
{
    return __atomic_load_n(&pool->paused, __ATOMIC_SEQ_CST);
}

/* A worker may pass its first paused check just before the owner pauses.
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

/* Owner: whether worker id is inside an announced batch. */
static inline bool glbx_dp_busy(glbx_dp_pool_t *pool, unsigned int id)
{
    return __atomic_load_n(&pool->threads[id].active, __ATOMIC_SEQ_CST);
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
 * Settle the worker count before starting. Explicit CPUs must be in the
 * effective affinity. Without a count, use one worker per listed CPU, or up
 * to four leaving one CPU for control. The name prefixes logs.
 */
int glbx_dp_resolve_workers(unsigned int *workers, const unsigned int *cpus,
        unsigned int cpu_count, const char *name);

#ifdef __cplusplus
}
#endif

#endif
