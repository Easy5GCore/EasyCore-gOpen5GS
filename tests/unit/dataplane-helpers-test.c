/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "glbx-dataplane.h"
#include "core/abts.h"

#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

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
    glbx_dp_tx_stats_t stats = {0};
    glbx_dp_tx_t tx = {.batch = 3, .wait_usec = 1000};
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
    tx.fd = sender;
    ABTS_INT_EQUAL(tc, 2, glbx_dp_send_batch(&tx, messages, 3, &stats));
    ABTS_INT_EQUAL(tc, sizeof(small), messages[0].msg_len);
    ABTS_INT_EQUAL(tc, 0, messages[1].msg_len);
    ABTS_INT_EQUAL(tc, sizeof(small), messages[2].msg_len);
    ABTS_TRUE(tc, stats.calls >= 2);
    ABTS_INT_EQUAL(tc, 3, stats.attempts);
    ABTS_INT_EQUAL(tc, 2, stats.sent);
    ABTS_INT_EQUAL(tc, 1, stats.errors);
    ABTS_INT_EQUAL(tc, 1, stats.dropped);
    ABTS_INT_EQUAL(tc, 0, stats.eagain);
    ABTS_INT_EQUAL(tc, 0, stats.waits);

    /* Batches of one take one call per datagram. */
    memset(&stats, 0, sizeof(stats));
    tx.batch = 1;
    iov[1].iov_base = small;
    iov[1].iov_len = sizeof(small);
    ABTS_INT_EQUAL(tc, 3, glbx_dp_send_batch(&tx, messages, 3, &stats));
    ABTS_INT_EQUAL(tc, 3, stats.calls);
    ABTS_INT_EQUAL(tc, 3, stats.sent);
    ABTS_INT_EQUAL(tc, 0, stats.dropped);

    close(sender);
    close(receiver);
}

#define BACKLOG 64
#define DATAGRAM 1000

/* A datagram socket pair whose sender fills after a few datagrams. Until
 * the receiver reads, every datagram stays charged to the sender's small
 * send buffer, as a GTP-U datagram does while it waits in a NIC queue. */
typedef struct backlog_s {
    int sender, receiver;
    pthread_t main;
    /* For the reader thread: how long it waits before it reads, whether
     * it interrupts the sender first, and what it read. */
    unsigned int delay_usec;
    bool interrupt;
    unsigned int received, reordered, last;
} backlog_t;

static bool open_backlog(backlog_t *backlog)
{
    int fds[2], size = 1;

    memset(backlog, 0, sizeof(*backlog));
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0, fds) != 0)
        return false;
    backlog->sender = fds[0];
    backlog->receiver = fds[1];
    backlog->main = pthread_self();
    /* The kernel raises this to its minimum, a few datagrams. */
    return setsockopt(backlog->sender, SOL_SOCKET, SO_SNDBUF, &size,
            sizeof(size)) == 0;
}

static void close_backlog(backlog_t *backlog)
{
    close(backlog->sender);
    close(backlog->receiver);
}

/* Datagram i carries i in its first bytes. */
static void prepare(struct mmsghdr messages[], struct iovec iov[],
        uint8_t data[][DATAGRAM], unsigned int count)
{
    unsigned int i;

    memset(messages, 0, count * sizeof(*messages));
    for (i = 0; i < count; i++) {
        memset(data[i], 0, DATAGRAM);
        memcpy(data[i], &i, sizeof(i));
        iov[i].iov_base = data[i];
        iov[i].iov_len = DATAGRAM;
        messages[i].msg_hdr.msg_iov = &iov[i];
        messages[i].msg_hdr.msg_iovlen = 1;
    }
}

/* Read everything queued, checking the order. */
static void drain(backlog_t *backlog)
{
    uint8_t data[DATAGRAM];
    unsigned int number;

    while (recv(backlog->receiver, data, sizeof(data), MSG_DONTWAIT) ==
            DATAGRAM) {
        memcpy(&number, data, sizeof(number));
        if (backlog->received && number != backlog->last + 1)
            backlog->reordered++;
        backlog->last = number;
        backlog->received++;
    }
}

static void *reader(void *data)
{
    backlog_t *backlog = data;
    ogs_time_t stop = ogs_get_monotonic_time() + ogs_time_from_sec(2);

    usleep(backlog->delay_usec);
    if (backlog->interrupt) {
        pthread_kill(backlog->main, SIGUSR1);
        usleep(backlog->delay_usec);
    }
    while (backlog->received < BACKLOG && ogs_get_monotonic_time() < stop) {
        drain(backlog);
        usleep(100);
    }
    return NULL;
}

static void ignore_signal(int number)
{
}

/* A full send buffer is waited out: once the reader catches up, every
 * datagram leaves, in order, and none is dropped. With data set, a signal
 * interrupts the wait first. */
static void test_send_batch_waits(abts_case *tc, void *data)
{
    static uint8_t payload[BACKLOG][DATAGRAM];
    struct mmsghdr messages[BACKLOG];
    struct iovec iov[BACKLOG];
    glbx_dp_tx_stats_t stats = {0};
    glbx_dp_tx_t tx = {.batch = 16, .wait_usec = 500000};
    struct sigaction action = {.sa_handler = ignore_signal}, previous;
    backlog_t backlog;
    pthread_t thread;
    bool interrupt = data != NULL;

    ABTS_TRUE(tc, open_backlog(&backlog));
    prepare(messages, iov, payload, BACKLOG);
    tx.fd = backlog.sender;
    backlog.delay_usec = 5000;
    backlog.interrupt = interrupt;
    /* No SA_RESTART: the signal ends the wait with EINTR. */
    ABTS_INT_EQUAL(tc, 0, sigaction(SIGUSR1, &action, &previous));
    ABTS_INT_EQUAL(tc, 0, pthread_create(&thread, NULL, reader, &backlog));

    ABTS_INT_EQUAL(tc, BACKLOG,
            glbx_dp_send_batch(&tx, messages, BACKLOG, &stats));
    pthread_join(thread, NULL);
    sigaction(SIGUSR1, &previous, NULL);

    ABTS_INT_EQUAL(tc, BACKLOG, backlog.received);
    ABTS_INT_EQUAL(tc, 0, backlog.reordered);
    ABTS_INT_EQUAL(tc, DATAGRAM, messages[BACKLOG - 1].msg_len);
    ABTS_INT_EQUAL(tc, BACKLOG, stats.attempts);
    ABTS_INT_EQUAL(tc, BACKLOG, stats.sent);
    ABTS_INT_EQUAL(tc, 0, stats.dropped);
    ABTS_TRUE(tc, stats.eagain >= 1);
    ABTS_TRUE(tc, stats.waits >= 1);
    ABTS_INT_EQUAL(tc, 0, stats.wait_timeouts);
    if (interrupt)
        ABTS_TRUE(tc, stats.eintr >= 1);
    ABTS_TRUE(tc, !tx.congested);
    close_backlog(&backlog);
}

/* Without a reader the wait is bounded: the rest of the batch is dropped
 * after wait_usec, and later calls drop at once until a datagram leaves. */
static void test_send_batch_bounded(abts_case *tc, void *data)
{
    static uint8_t payload[BACKLOG][DATAGRAM];
    struct mmsghdr messages[BACKLOG];
    struct iovec iov[BACKLOG];
    glbx_dp_tx_stats_t stats = {0};
    glbx_dp_tx_t tx = {.batch = 16, .wait_usec = 2000};
    backlog_t backlog;
    ogs_time_t start, took;
    unsigned int sent, i;

    ABTS_TRUE(tc, open_backlog(&backlog));
    prepare(messages, iov, payload, BACKLOG);
    tx.fd = backlog.sender;

    start = ogs_get_monotonic_time();
    sent = glbx_dp_send_batch(&tx, messages, BACKLOG, &stats);
    took = ogs_get_monotonic_time() - start;
    ABTS_TRUE(tc, sent > 0 && sent < BACKLOG);
    ABTS_TRUE(tc, took >= 2000);
    ABTS_TRUE(tc, took < ogs_time_from_msec(100));
    ABTS_INT_EQUAL(tc, sent, stats.sent);
    ABTS_INT_EQUAL(tc, BACKLOG - sent, stats.dropped);
    ABTS_INT_EQUAL(tc, 1, stats.waits);
    ABTS_INT_EQUAL(tc, 1, stats.wait_timeouts);
    ABTS_TRUE(tc, tx.congested);
    /* The sent prefix is marked, the dropped suffix is not. */
    for (i = 0; i < BACKLOG; i++)
        ABTS_INT_EQUAL(tc, i < sent ? DATAGRAM : 0, messages[i].msg_len);

    /* Still full: no second wait. */
    memset(&stats, 0, sizeof(stats));
    start = ogs_get_monotonic_time();
    ABTS_INT_EQUAL(tc, 0, glbx_dp_send_batch(&tx, messages, 4, &stats));
    ABTS_TRUE(tc, ogs_get_monotonic_time() - start < 1000);
    ABTS_INT_EQUAL(tc, 0, stats.waits);
    ABTS_INT_EQUAL(tc, 1, stats.eagain);
    ABTS_INT_EQUAL(tc, 4, stats.dropped);

    /* Once the queue drains, sending works and waiting is allowed again. */
    drain(&backlog);
    ABTS_INT_EQUAL(tc, sent, backlog.received);
    ABTS_INT_EQUAL(tc, 0, backlog.reordered);
    memset(&stats, 0, sizeof(stats));
    ABTS_INT_EQUAL(tc, 1, glbx_dp_send_batch(&tx, messages, 1, &stats));
    ABTS_TRUE(tc, !tx.congested);

    /* wait_usec 0 drops at once, as before. */
    tx.wait_usec = 0;
    memset(&stats, 0, sizeof(stats));
    start = ogs_get_monotonic_time();
    sent = glbx_dp_send_batch(&tx, messages, BACKLOG, &stats);
    ABTS_TRUE(tc, sent < BACKLOG);
    ABTS_TRUE(tc, ogs_get_monotonic_time() - start < 1000);
    ABTS_INT_EQUAL(tc, 0, stats.waits);
    ABTS_INT_EQUAL(tc, BACKLOG - sent, stats.dropped);
    close_backlog(&backlog);
}

abts_suite *test_dataplane_helpers(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_index, NULL);
    abts_run_test(suite, test_send_batch, NULL);
    abts_run_test(suite, test_send_batch_waits, NULL);
    abts_run_test(suite, test_send_batch_waits, (void *)"interrupted");
    abts_run_test(suite, test_send_batch_bounded, NULL);

    return suite;
}
