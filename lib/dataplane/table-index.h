/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(GLBX_DP_INSIDE) && !defined(GLBX_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef GLBX_DATAPLANE_TABLE_INDEX_H
#define GLBX_DATAPLANE_TABLE_INDEX_H

#include "ogs-core.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * An open-addressed hash index over the entries of a forwarding table. A
 * slot holds an entry number counted from 1, so 0 marks it empty. The
 * owner builds it once with unique keys; workers then only read it.
 * Keys that hash alike share a probe sequence, so a reader compares the
 * key of each entry the sequence yields.
 */
typedef struct glbx_dp_index_s {
    size_t capacity;    /* A power of two, at least twice the entries */
    size_t *slots;
} glbx_dp_index_t;

/* Allocate an empty index for up to entries keys. OGS_OK or OGS_ERROR. */
int glbx_dp_index_init(glbx_dp_index_t *index, size_t entries);
void glbx_dp_index_free(glbx_dp_index_t *index);
/* Index entry, counted from 0, under key. */
void glbx_dp_index_add(glbx_dp_index_t *index, const void *key, size_t size,
        size_t entry);

/* FNV-1a over the key, folded to a slot. */
static inline size_t glbx_dp_index_slot(const glbx_dp_index_t *index,
        const void *key, size_t size)
{
    const uint8_t *bytes = key;
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t i;

    for (i = 0; i < size; i++) {
        hash ^= bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return (size_t)(hash ^ (hash >> 32)) & (index->capacity - 1);
}

/*
 * The entries that may hold key, in probe order. Each returns an entry
 * number counted from 0, or SIZE_MAX at the end. For example:
 *
 *   for (entry = glbx_dp_index_first(index, &key, sizeof(key), &slot);
 *           entry != SIZE_MAX; entry = glbx_dp_index_next(index, &slot))
 *       if (table[entry].key == key)
 *           return &table[entry];
 */
static inline size_t glbx_dp_index_next(const glbx_dp_index_t *index,
        size_t *slot)
{
    size_t number;

    *slot = (*slot + 1) & (index->capacity - 1);
    number = index->slots[*slot];
    return number ? number - 1 : SIZE_MAX;
}

static inline size_t glbx_dp_index_first(const glbx_dp_index_t *index,
        const void *key, size_t size, size_t *slot)
{
    size_t number;

    if (!index->slots)
        return SIZE_MAX;
    *slot = glbx_dp_index_slot(index, key, size);
    number = index->slots[*slot];
    return number ? number - 1 : SIZE_MAX;
}

#ifdef __cplusplus
}
#endif

#endif
