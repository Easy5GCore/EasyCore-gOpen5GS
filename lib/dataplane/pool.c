/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "pool.h"

#include <errno.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

static void signal_eventfd(int fd)
{
    const uint64_t one = 1;
    ssize_t written;

    do {
        written = write(fd, &one, sizeof(one));
    } while (written < 0 && errno == EINTR);
}

void glbx_dp_kick(glbx_dp_pool_t *pool)
{
    signal_eventfd(pool->notify);
}

bool glbx_dp_clear_kicks(glbx_dp_pool_t *pool)
{
    uint64_t kicks;
    ssize_t received;

    do {
        received = read(pool->notify, &kicks, sizeof(kicks));
    } while (received < 0 && errno == EINTR);
    return received >= 0 || errno == EAGAIN;
}

void glbx_dp_idle(void)
{
    const struct timespec delay = {.tv_nsec = 50000};
    nanosleep(&delay, NULL);
}

int glbx_dp_pool_open(glbx_dp_pool_t *pool)
{
    memset(pool, 0, sizeof(*pool));
    pool->paused = true;
    pool->notify = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    pool->shutdown = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (pool->notify < 0 || pool->shutdown < 0) {
        glbx_dp_pool_close(pool);
        return OGS_ERROR;
    }
    return OGS_OK;
}

int glbx_dp_pool_spawn(glbx_dp_pool_t *pool, unsigned int id,
        const char *prefix, int cpu, void *(*main)(void *), void *arg)
{
    glbx_dp_thread_t *thread;
    pthread_attr_t attr;
    char name[16];
    int status;

    ogs_assert(id < GLBX_DP_MAX_WORKERS);
    thread = &pool->threads[id];
    ogs_assert(!thread->started);
    status = pthread_attr_init(&attr);
    if (status) {
        errno = status;
        return OGS_ERROR;
    }
    if (cpu >= 0) {
        cpu_set_t placement;

        CPU_ZERO(&placement);
        CPU_SET(cpu, &placement);
        status = pthread_attr_setaffinity_np(&attr, sizeof(placement), &placement);
    }
    if (!status)
        status = pthread_create(&thread->thread, &attr, main, arg);
    pthread_attr_destroy(&attr);
    if (status) {
        errno = status;
        return OGS_ERROR;
    }
    thread->started = true;
    if (pool->count <= id)
        pool->count = id + 1;
    snprintf(name, sizeof(name), "%s-%u", prefix, id);
    pthread_setname_np(thread->thread, name);
    return OGS_OK;
}

void glbx_dp_pool_stop(glbx_dp_pool_t *pool)
{
    unsigned int i;

    __atomic_store_n(&pool->stopped, true, __ATOMIC_RELEASE);
    if (pool->shutdown >= 0)
        signal_eventfd(pool->shutdown);
    for (i = 0; i < pool->count; i++) {
        if (pool->threads[i].started) {
            pthread_join(pool->threads[i].thread, NULL);
            pool->threads[i].started = false;
        }
        pool->threads[i].active = false;
    }
}

void glbx_dp_pool_close(glbx_dp_pool_t *pool)
{
    if (pool->notify >= 0) {
        close(pool->notify);
        pool->notify = -1;
    }
    if (pool->shutdown >= 0) {
        close(pool->shutdown);
        pool->shutdown = -1;
    }
    pool->count = 0;
}

void glbx_dp_pause(glbx_dp_pool_t *pool)
{
    unsigned int i;

    __atomic_store_n(&pool->paused, true, __ATOMIC_SEQ_CST);
    for (i = 0; i < pool->count; i++) {
        while (__atomic_load_n(&pool->threads[i].active, __ATOMIC_SEQ_CST))
            glbx_dp_idle();
    }
}

void glbx_dp_resume(glbx_dp_pool_t *pool)
{
    __atomic_store_n(&pool->paused, false, __ATOMIC_SEQ_CST);
}

int glbx_dp_resolve_workers(unsigned int *workers, const unsigned int *cpus,
        unsigned int cpu_count, const char *name)
{
    cpu_set_t allowed;
    unsigned int i;
    int available;

    if (sched_getaffinity(0, sizeof(allowed), &allowed) < 0) {
        ogs_log_message(OGS_LOG_ERROR, errno, "Cannot read %s CPU affinity", name);
        return OGS_ERROR;
    }
    available = CPU_COUNT(&allowed);

    for (i = 0; i < cpu_count; i++) {
        if (!CPU_ISSET(cpus[i], &allowed)) {
            ogs_error("%s worker CPU %u is outside effective affinity",
                    name, cpus[i]);
            return OGS_ERROR;
        }
    }

    if (!*workers)
        *workers = cpu_count ? cpu_count : ogs_min(4, ogs_max(1, available - 1));
    if ((int)*workers > available)
        ogs_warn("%s will schedule %u unpinned workers on %d CPUs",
                name, *workers, available);

    return OGS_OK;
}
