/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "glbx-dataplane.h"
#include "core/abts.h"

#include <sys/socket.h>

abts_suite *test_dataplane_helpers(abts_suite *suite);

#define KEYS 1000

static size_t find(const glbx_dp_index_t *index, const uint32_t *table,
        uint32_t key)
{
    size_t entry, slot;

    for (entry = glbx_dp_index_first(index, &key, sizeof(key), &slot);
            entry != SIZE_MAX; entry = glbx_dp_index_next(index, &slot)) {
        if (table[entry] == key)
            return entry;
    }
    return SIZE_MAX;
}

/* Every key is found through its probe sequence, and no absent key is. */
static void test_index(abts_case *tc, void *data)
{
    static uint32_t table[KEYS];
    glbx_dp_index_t index;
    size_t i, misses = 0, strays = 0;

    ABTS_INT_EQUAL(tc, OGS_OK, glbx_dp_index_init(&index, 0));
    ABTS_TRUE(tc, find(&index, table, 1) == SIZE_MAX);
    glbx_dp_index_free(&index);

    ABTS_INT_EQUAL(tc, OGS_OK, glbx_dp_index_init(&index, KEYS));
    ABTS_TRUE(tc, index.capacity >= 2 * KEYS);
    ABTS_TRUE(tc, GLBX_DP_RING_SIZE_VALID(index.capacity));
    for (i = 0; i < KEYS; i++) {
        /* Strided keys, so many share low bits. */
        table[i] = (uint32_t)(i * 4096 + 1);
        glbx_dp_index_add(&index, &table[i], sizeof(table[i]), i);
    }
    for (i = 0; i < KEYS; i++) {
        if (find(&index, table, table[i]) != i)
            misses++;
        if (find(&index, table, (uint32_t)(i * 4096 + 2)) != SIZE_MAX)
            strays++;
    }
    ABTS_INT_EQUAL(tc, 0, misses);
    ABTS_INT_EQUAL(tc, 0, strays);
    glbx_dp_index_free(&index);
    ABTS_TRUE(tc, index.slots == NULL);
}

/* A datagram the kernel refuses alone is skipped, and msg_len tells the
 * caller which were sent. */
static void test_send_batch(abts_case *tc, void *data)
{
    static uint8_t large[70000];
    uint8_t small[32] = {0};
    struct sockaddr_in to = {0};
    socklen_t length = sizeof(to);
    struct mmsghdr messages[3];
    struct iovec iov[3];
    uint64_t calls = 0;
    int receiver, sender;
    unsigned int i;

    receiver = socket(AF_INET, SOCK_DGRAM, 0);
    sender = socket(AF_INET, SOCK_DGRAM, 0);
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htobe32(INADDR_LOOPBACK);
    ABTS_TRUE(tc, receiver >= 0 && sender >= 0);
    ABTS_INT_EQUAL(tc, 0, bind(receiver, (struct sockaddr *)&to, sizeof(to)));
    ABTS_INT_EQUAL(tc, 0, getsockname(receiver, (struct sockaddr *)&to,
                &length));

    memset(messages, 0, sizeof(messages));
    for (i = 0; i < 3; i++) {
        /* The middle datagram is over the UDP limit. */
        iov[i].iov_base = i == 1 ? large : small;
        iov[i].iov_len = i == 1 ? sizeof(large) : sizeof(small);
        messages[i].msg_hdr.msg_iov = &iov[i];
        messages[i].msg_hdr.msg_iovlen = 1;
        messages[i].msg_hdr.msg_name = &to;
        messages[i].msg_hdr.msg_namelen = sizeof(to);
        messages[i].msg_len = 99;
    }
    ABTS_INT_EQUAL(tc, 2, glbx_dp_send_batch(sender, messages, 3, 3, &calls));
    ABTS_INT_EQUAL(tc, sizeof(small), messages[0].msg_len);
    ABTS_INT_EQUAL(tc, 0, messages[1].msg_len);
    ABTS_INT_EQUAL(tc, sizeof(small), messages[2].msg_len);
    ABTS_TRUE(tc, calls >= 2);

    /* Batches of one take one call per datagram. */
    calls = 0;
    iov[1].iov_base = small;
    iov[1].iov_len = sizeof(small);
    ABTS_INT_EQUAL(tc, 3, glbx_dp_send_batch(sender, messages, 3, 1, &calls));
    ABTS_INT_EQUAL(tc, 3, calls);

    close(sender);
    close(receiver);
}

abts_suite *test_dataplane_helpers(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_index, NULL);
    abts_run_test(suite, test_send_batch, NULL);

    return suite;
}
