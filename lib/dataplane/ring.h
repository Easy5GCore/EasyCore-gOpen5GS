/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef GLBX_DATAPLANE_RING_H
#define GLBX_DATAPLANE_RING_H

#include "ogs-core.h"

/*
 * Index pair for a bounded single-producer, single-consumer ring. The caller
 * owns the slot array. Only the producer writes head and only the consumer
 * writes tail. Indexes run freely and wrap with unsigned arithmetic, so a
 * size that is not a power of two must divide 2^32.
 */
typedef struct glbx_dp_ring_s {
    unsigned int head __attribute__((aligned(64)));
    unsigned int tail __attribute__((aligned(64)));
} glbx_dp_ring_t;

/* Producer: the next free slot, or false when size entries are queued. */
static inline bool glbx_dp_ring_reserve(glbx_dp_ring_t *ring,
        unsigned int size, unsigned int *slot)
{
    unsigned int head = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);

    if (head - __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE) >= size)
        return false;
    *slot = head % size;
    return true;
}

/* Producer: make the reserved slot visible. A single writer needs no locked
 * instruction. */
static inline void glbx_dp_ring_publish(glbx_dp_ring_t *ring)
{
    __atomic_store_n(&ring->head,
            __atomic_load_n(&ring->head, __ATOMIC_RELAXED) + 1,
            __ATOMIC_RELEASE);
}

/* Producer: whether the consumer still holds published entries. */
static inline bool glbx_dp_ring_pending(glbx_dp_ring_t *ring)
{
    return __atomic_load_n(&ring->head, __ATOMIC_RELAXED) !=
        __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
}

/* Consumer: entries run from *tail up to the returned head. */
static inline unsigned int glbx_dp_ring_consume(glbx_dp_ring_t *ring,
        unsigned int *tail)
{
    *tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    return __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
}

/* Consumer: return every slot before tail to the producer. */
static inline void glbx_dp_ring_release(glbx_dp_ring_t *ring, unsigned int tail)
{
    __atomic_store_n(&ring->tail, tail, __ATOMIC_RELEASE);
}

/* Consumer: whether published entries remain. */
static inline bool glbx_dp_ring_ready(glbx_dp_ring_t *ring)
{
    return __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE) !=
        __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
}

#endif
