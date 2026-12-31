/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(ECG_DP_INSIDE) && !defined(ECG_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef ECG_DATAPLANE_POOL_H
#define ECG_DATAPLANE_POOL_H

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
 * pool functions. Workers use the inline helpers and ecg_dp_kick().
 */
typedef struct ecg_dp_thread_s {
    bool active __attribute__((aligned(ECG_DP_CACHE_LINE)));
    bool started;
    pthread_t thread;
} ecg_dp_thread_t;

typedef struct ecg_dp_pool_s {
    ecg_dp_thread_t threads[ECG_DP_MAX_WORKERS];
    unsigned int count;
    /* A worker asks the owner to drain its rings. */
    int notify;
    /* Stays readable until every worker has exited. */
    int shutdown;
    bool stopped, paused;
} ecg_dp_pool_t;

#define ECG_DP_POOL_INITIALIZER {.notify = -1, .shutdown = -1}

/* Worker: wake the owner's poll on pool->notify. */
void ecg_dp_kick(ecg_dp_pool_t *pool);
/* Owner: consume the kicks pending on pool->notify. False when reading
 * the eventfd failed. */
bool ecg_dp_clear_kicks(ecg_dp_pool_t *pool);

static inline bool ecg_dp_stopped(ecg_dp_pool_t *pool)
{
    return __atomic_load_n(&pool->stopped, __ATOMIC_ACQUIRE);
}

static inline bool ecg_dp_paused(ecg_dp_pool_t *pool)
{
    return __atomic_load_n(&pool->paused, __ATOMIC_SEQ_CST);
}

/* A worker may pass its first paused check just before the owner pauses.
 * Returns false, with nothing announced, if the owner is updating. */
static inline bool ecg_dp_batch_begin(ecg_dp_pool_t *pool, unsigned int id)
{
    __atomic_store_n(&pool->threads[id].active, true, __ATOMIC_SEQ_CST);
    if (ecg_dp_paused(pool)) {
        __atomic_store_n(&pool->threads[id].active, false, __ATOMIC_SEQ_CST);
        return false;
    }
    return true;
}

static inline void ecg_dp_batch_end(ecg_dp_pool_t *pool, unsigned int id)
{
    __atomic_store_n(&pool->threads[id].active, false, __ATOMIC_SEQ_CST);
}

/* Owner: whether worker id is inside an announced batch. */
static inline bool ecg_dp_busy(ecg_dp_pool_t *pool, unsigned int id)
{
    return __atomic_load_n(&pool->threads[id].active, __ATOMIC_SEQ_CST);
}

/* Short sleep for a paused worker or one waiting for its rings to drain. */
void ecg_dp_idle(void);

/* Create the eventfds. The pool starts paused. */
int ecg_dp_pool_open(ecg_dp_pool_t *pool);
/* Start worker id with pthread name "<prefix>-<id>", pinned when cpu >= 0. */
int ecg_dp_pool_spawn(ecg_dp_pool_t *pool, unsigned int id,
        const char *prefix, int cpu, void *(*main)(void *), void *arg);
/* Stop and join every started worker. The pool can then be drained. */
void ecg_dp_pool_stop(ecg_dp_pool_t *pool);
void ecg_dp_pool_close(ecg_dp_pool_t *pool);

/* Wait until no worker has an announced batch. Workers stay idle until
 * ecg_dp_resume(). */
void ecg_dp_pause(ecg_dp_pool_t *pool);
void ecg_dp_resume(ecg_dp_pool_t *pool);

/*
 * Settle the worker count before starting. Explicit CPUs must be in the
 * effective affinity. Without a count, use one worker per listed CPU, or up
 * to four leaving one CPU for control. The name prefixes logs.
 */
int ecg_dp_resolve_workers(unsigned int *workers, const unsigned int *cpus,
        unsigned int cpu_count, const char *name);

#ifdef __cplusplus
}
#endif

#endif
