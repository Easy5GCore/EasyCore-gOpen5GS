/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "table-index.h"

int ecg_dp_index_init(ecg_dp_index_t *index, size_t entries)
{
    size_t capacity = 1;

    memset(index, 0, sizeof(*index));
    if (!entries)
        return OGS_OK;
    if (entries > SIZE_MAX / 4)
        return OGS_ERROR;
    while (capacity < 2 * entries)
        capacity *= 2;
    index->slots = calloc(capacity, sizeof(*index->slots));
    if (!index->slots)
        return OGS_ERROR;
    index->capacity = capacity;
    return OGS_OK;
}

void ecg_dp_index_free(ecg_dp_index_t *index)
{
    free(index->slots);
    memset(index, 0, sizeof(*index));
}

void ecg_dp_index_add(ecg_dp_index_t *index, const void *key, size_t size,
        size_t entry)
{
    size_t slot = ecg_dp_index_slot(index, key, size);

    ogs_assert(index->slots);
    /* Under half full, so an empty slot follows. */
    while (index->slots[slot])
        slot = (slot + 1) & (index->capacity - 1);
    index->slots[slot] = entry + 1;
}
