/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "relay.h"
#include "state.h"
#include "glbx-dataplane.h"

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#define RING_SIZE 128
#define PACKET_SPACE OGS_MAX_PKT_LEN
/* Bounds the owner's End Marker flush under sustained load. */
#define FLUSH_BATCHES 1024
/* How long End Markers wait for the workers' transmit queues. */
#define TRANSMIT_WAIT_MSEC 10

_Static_assert(SGWU_NATIVE_MAX_WORKERS <= GLBX_DP_MAX_WORKERS,
        "the shared pool bounds the SGW-U workers");
_Static_assert(GLBX_DP_RING_SIZE_VALID(RING_SIZE),
        "ring slots wrap with the free-running indexes");

/* EXCEPTION counts packets handed to the owner's reference path. */
enum relay_count {
    UPLINK, DOWNLINK, UPLINK_BYTES, DOWNLINK_BYTES, EXCEPTION, DROP,
    RX_BATCH, TX_BATCH, N_COUNTS
};

static const char *const count_name[N_COUNTS] = {
    "uplink", "downlink", "uplink_bytes", "downlink_bytes", "exceptions",
    "drops", "receive_batches", "transmit_batches",
};

struct exception_packet {
    ogs_sockaddr_t peer;
    unsigned int length;
    uint8_t data[PACKET_SPACE];
};

struct relay_worker {
    unsigned int id;
    int sock;
    bool draining;          /* Owner only */
    glbx_dp_ring_t exceptions;
    uint64_t counts[N_COUNTS];
    struct exception_packet exception_data[RING_SIZE];
    uint8_t packets[SGWU_IO_MAX_BATCH][PACKET_SPACE];
};

static struct {
    glbx_dp_pool_t pool;
    struct relay_worker *workers[SGWU_NATIVE_MAX_WORKERS];
    ogs_poll_t *poll;
    sgwu_dp_state_t *state;
    sgwu_native_exception_cb exception;
    const ogs_sock_t *control;
    unsigned int count, receive_batch, transmit_batch;
    bool flushing;
} native = {.pool = GLBX_DP_POOL_INITIALIZER};

static unsigned int read_be16(const uint8_t *data)
{
    return (unsigned int)data[0] << 8 | data[1];
}

/*
 * The G-PDU header length to replace, or zero for the reference path. The
 * reference relay encapsulates a fresh header without a sequence number, so
 * a sequence-only header is replaced too. Extension headers, an N-PDU number
 * and empty G-PDUs keep the reference handling. TS 29.281 clause 5.1.
 */
static unsigned int parse_gpdu(const uint8_t *data, unsigned int length,
        uint32_t *teid)
{
    uint32_t wire;
    unsigned int header;

    if (length <= OGS_GTPV1U_HEADER_LEN || data[1] != OGS_GTPU_MSGTYPE_GPDU ||
            read_be16(data + 2) != length - OGS_GTPV1U_HEADER_LEN)
        return 0;
    if (data[0] == (OGS_GTP2_VERSION_1 << 5 | OGS_GTPU_FLAGS_PT))
        header = OGS_GTPV1U_HEADER_LEN;
    else if (data[0] == (OGS_GTP2_VERSION_1 << 5 | OGS_GTPU_FLAGS_PT |
                OGS_GTPU_FLAGS_S))
        header = OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN;
    else
        return 0;
    if (length <= header)
        return 0;
    memcpy(&wire, data + 4, sizeof(wire));
    *teid = be32toh(wire);
    return header;
}

static void enqueue_exception(struct relay_worker *worker, const uint8_t *data,
        unsigned int length, const ogs_sockaddr_t *peer, uint64_t count[])
{
    struct exception_packet *packet;
    unsigned int slot;

    if (!glbx_dp_ring_reserve(&worker->exceptions, RING_SIZE, &slot)) {
        count[DROP]++;
        return;
    }
    packet = &worker->exception_data[slot];
    packet->peer = *peer;
    packet->length = length;
    memcpy(packet->data, data, length);
    glbx_dp_ring_publish(&worker->exceptions);
    count[EXCEPTION]++;
}

static void transmit(struct relay_worker *worker, struct mmsghdr messages[],
        const unsigned int direction[], unsigned int size, uint64_t count[])
{
    unsigned int offset = 0;
    bool interrupted = false;

    while (offset < size) {
        int sent;

        count[TX_BATCH]++;
        sent = sendmmsg(worker->sock, messages + offset,
                ogs_min(size - offset, native.transmit_batch), MSG_DONTWAIT);
        if (sent > 0) {
            int i;

            for (i = 0; i < sent; i++) {
                unsigned int d = direction[offset + i];
                const struct iovec *iov = messages[offset + i].msg_hdr.msg_iov;

                count[d == SGWU_DP_UPLINK ? UPLINK : DOWNLINK]++;
                count[d == SGWU_DP_UPLINK ? UPLINK_BYTES : DOWNLINK_BYTES] +=
                    iov->iov_len - OGS_GTPV1U_HEADER_LEN;
            }
            offset += sent;
            interrupted = false;
        } else if (sent < 0 && errno == EINTR && !interrupted)
            interrupted = true;
        else if (!sent || errno == EAGAIN || errno == EINTR) {
            /* Drop the unsent suffix under congestion, as the UPF does. */
            count[DROP] += size - offset;
            break;
        } else {
            count[DROP]++;
            offset++;
        }
    }
}

/* Returns the number of datagrams read, or -1 when the socket is empty. */
static int relay_batch(struct relay_worker *worker, const sgwu_dp_state_t *state,
        uint64_t count[])
{
    struct mmsghdr in[SGWU_IO_MAX_BATCH] = {0}, out[SGWU_IO_MAX_BATCH] = {0};
    struct iovec iov_in[SGWU_IO_MAX_BATCH], iov_out[SGWU_IO_MAX_BATCH];
    ogs_sockaddr_t peers[SGWU_IO_MAX_BATCH];
    unsigned int direction[SGWU_IO_MAX_BATCH];
    unsigned int queued = 0;
    bool defer = false;
    int i, received;

    for (i = 0; i < (int)native.receive_batch; i++) {
        iov_in[i].iov_base = worker->packets[i];
        iov_in[i].iov_len = PACKET_SPACE;
        in[i].msg_hdr.msg_iov = &iov_in[i];
        in[i].msg_hdr.msg_iovlen = 1;
        in[i].msg_hdr.msg_name = &peers[i].sa;
        in[i].msg_hdr.msg_namelen = sizeof(peers[i].ss);
    }
    count[RX_BATCH]++;
    received = recvmmsg(worker->sock, in, native.receive_batch, MSG_DONTWAIT, NULL);
    if (received <= 0) {
        if (received < 0 && errno != EAGAIN && errno != EINTR)
            count[DROP]++;
        return -1;
    }

    for (i = 0; i < received; i++) {
        uint8_t *data = worker->packets[i];
        unsigned int length = in[i].msg_len, header;
        const sgwu_dp_tunnel_t *tunnel;
        uint32_t teid, wire;

        if ((in[i].msg_hdr.msg_flags & MSG_TRUNC) || length > PACKET_SPACE) {
            count[DROP]++;
            continue;
        }
        header = parse_gpdu(data, length, &teid);
        if (defer || !header || !state ||
                !(tunnel = sgwu_dp_lookup_teid(state, teid))) {
            /* Send what precedes it, then keep the rest of the batch in
             * receive order on the owner queue. */
            transmit(worker, out, direction, queued, count);
            queued = 0;
            defer = true;
            enqueue_exception(worker, data, length, &peers[i], count);
            continue;
        }

        /* Write a fresh 8-byte G-PDU header over the end of the old one. */
        data += header - OGS_GTPV1U_HEADER_LEN;
        length -= header - OGS_GTPV1U_HEADER_LEN;
        data[0] = OGS_GTP2_VERSION_1 << 5 | OGS_GTPU_FLAGS_PT;
        data[1] = OGS_GTPU_MSGTYPE_GPDU;
        data[2] = (length - OGS_GTPV1U_HEADER_LEN) >> 8;
        data[3] = (length - OGS_GTPV1U_HEADER_LEN) & 0xff;
        wire = htobe32(tunnel->remote_teid);
        memcpy(data + 4, &wire, sizeof(wire));

        iov_out[queued].iov_base = data;
        iov_out[queued].iov_len = length;
        out[queued].msg_hdr.msg_iov = &iov_out[queued];
        out[queued].msg_hdr.msg_iovlen = 1;
        out[queued].msg_hdr.msg_name = (void *)&tunnel->peer.sa;
        out[queued].msg_hdr.msg_namelen = ogs_sockaddr_len(&tunnel->peer);
        direction[queued] = tunnel->direction;
        queued++;
    }
    transmit(worker, out, direction, queued, count);
    return received;
}

static void add_counts(struct relay_worker *worker, const uint64_t count[])
{
    unsigned int i;

    for (i = 0; i < N_COUNTS; i++) {
        if (count[i])
            __atomic_add_fetch(&worker->counts[i], count[i], __ATOMIC_RELAXED);
    }
}

static void *relay_main(void *arg)
{
    struct relay_worker *worker = arg;
    struct pollfd fds[] = {
        {worker->sock, POLLIN, 0}, {native.pool.shutdown, POLLIN, 0},
    };

    while (!glbx_dp_stopped(&native.pool)) {
        uint64_t count[N_COUNTS] = {0};

        if (glbx_dp_paused(&native.pool) ||
                glbx_dp_ring_pending(&worker->exceptions)) {
            glbx_dp_idle();
            continue;
        }
        if (poll(fds, OGS_ARRAY_SIZE(fds), -1) <= 0)
            continue;
        /* Leave the shutdown notification readable until all workers exit. */
        if (fds[1].revents & POLLIN)
            break;
        if (!glbx_dp_batch_begin(&native.pool, worker->id))
            continue;
        if (fds[0].revents & (POLLIN | POLLERR))
            relay_batch(worker, native.state, count);
        add_counts(worker, count);
        if (count[EXCEPTION])
            glbx_dp_kick(&native.pool);
        glbx_dp_batch_end(&native.pool, worker->id);
    }
    return NULL;
}

static void drain_worker(struct relay_worker *worker, unsigned int limit)
{
    unsigned int tail, i, head;

    /* The reference path can flush from inside this loop. */
    if (worker->draining)
        return;
    worker->draining = true;
    head = glbx_dp_ring_peek(&worker->exceptions, &tail);
    for (i = 0; tail != head && i < limit; tail++, i++) {
        const struct exception_packet *packet =
            &worker->exception_data[tail % RING_SIZE];

        native.exception(packet->data, packet->length, &packet->peer);
    }
    glbx_dp_ring_release(&worker->exceptions, tail);
    worker->draining = false;
}

static void drain_native_events(short when, ogs_socket_t fd, void *unused)
{
    unsigned int i;
    uint64_t wakeups;
    ssize_t received;
    bool more = false;

    do {
        received = read(fd, &wakeups, sizeof(wakeups));
    } while (received < 0 && errno == EINTR);
    if (received < 0 && errno != EAGAIN)
        return;

    for (i = 0; i < native.count; i++) {
        drain_worker(native.workers[i], SGWU_IO_MAX_BATCH);
        if (glbx_dp_ring_ready(&native.workers[i]->exceptions))
            more = true;
    }
    if (more)
        glbx_dp_kick(&native.pool);
}

int sgwu_native_resolve_workers(void)
{
    sgwu_io_config_t *io = &sgwu_self()->io;

    return glbx_dp_resolve_workers(&io->workers, io->cpu_affinity,
            io->affinity_count, "Native SGW-U");
}

void sgwu_native_before_update(void)
{
    unsigned int i;

    if (!native.count)
        return;
    glbx_dp_pause(&native.pool);
    for (i = 0; i < native.count; i++)
        drain_worker(native.workers[i], RING_SIZE);
}

void sgwu_native_wait_transmitted(void)
{
    ogs_time_t deadline;
    unsigned int i;

    if (!native.count)
        return;
    ogs_assert(glbx_dp_paused(&native.pool));
    deadline = ogs_get_monotonic_time() +
        ogs_time_from_msec(TRANSMIT_WAIT_MSEC);
    for (i = 0; i < native.count; i++) {
        if (!glbx_dp_wait_transmitted(native.workers[i]->sock, deadline)) {
            ogs_warn("SGW-U relay worker %u is still transmitting after "
                    "%d ms, sending the End Marker anyway",
                    i, TRANSMIT_WAIT_MSEC);
            return;
        }
    }
}

void sgwu_native_after_update(void)
{
    sgwu_dp_state_t *next;

    if (!native.count)
        return;
    next = sgwu_dp_state_build(native.control);
    if (!next)
        ogs_error("Native SGW-U table allocation failed, "
                "using exception forwarding until rebuild");
    sgwu_dp_state_free(native.state);
    native.state = next;
    glbx_dp_resume(&native.pool);
}

/*
 * The owner relays what workers have not yet read, under the published
 * table, so an End Marker follows earlier G-PDUs of the tunnel. A worker
 * whose exception ring still holds older packets keeps its socket queue,
 * because relaying that queue first would overtake them.
 */
void sgwu_native_flush(void)
{
    unsigned int i, batch;
    bool resume;

    if (!native.count || native.flushing || glbx_dp_stopped(&native.pool))
        return;
    native.flushing = true;
    /* Inside before_update the workers are paused and the table is still
     * the one the arriving packets were sent against. */
    resume = !glbx_dp_paused(&native.pool);
    if (resume)
        glbx_dp_pause(&native.pool);
    for (i = 0; i < native.count; i++) {
        struct relay_worker *worker = native.workers[i];

        drain_worker(worker, RING_SIZE);
        for (batch = 0; batch < FLUSH_BATCHES; batch++) {
            uint64_t count[N_COUNTS] = {0};
            int received;

            if (glbx_dp_ring_pending(&worker->exceptions))
                break;
            received = relay_batch(worker, native.state, count);
            add_counts(worker, count);
            drain_worker(worker, RING_SIZE);
            if (received < (int)native.receive_batch)
                break;
        }
    }
    if (resume)
        glbx_dp_resume(&native.pool);
    native.flushing = false;
}

int sgwu_native_start(ogs_sock_t *const sockets[], ogs_sock_t *control,
        sgwu_native_exception_cb exception)
{
    const sgwu_io_config_t *io = &sgwu_self()->io;
    unsigned int i;

    native.exception = exception;
    native.control = control;
    native.receive_batch = io->receive_batch;
    native.transmit_batch = io->transmit_batch;
    if (glbx_dp_pool_open(&native.pool) != OGS_OK)
        goto fail;
    native.poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN,
            native.pool.notify, drain_native_events, NULL);
    if (!native.poll)
        goto fail;

    for (i = 0; i < io->workers; i++) {
        struct relay_worker *worker = NULL;
        int status;

        status = posix_memalign((void **)&worker, GLBX_DP_CACHE_LINE,
                sizeof(*worker));
        if (status) {
            errno = status;
            goto fail;
        }
        /* The packet buffers are the struct's tail and need no zeroing. */
        memset(worker, 0, offsetof(struct relay_worker, exception_data));
        native.workers[i] = worker;
        native.count++;
        worker->id = i;
        worker->sock = sockets[i]->fd;
        if (glbx_dp_pool_spawn(&native.pool, i, "glbx-relay",
                    io->affinity_count ? (int)io->cpu_affinity[i] : -1,
                    relay_main, worker) != OGS_OK)
            goto fail;
    }

    native.state = sgwu_dp_state_build(control);
    if (!native.state)
        goto fail;
    glbx_dp_resume(&native.pool);
    ogs_info("SGW-U native relay backend, workers %u, GTP-U reuseport "
            "sockets %u, receive batch %u, transmit batch %u",
            io->workers, io->workers + 1, io->receive_batch, io->transmit_batch);
    return OGS_OK;

fail:
    ogs_log_message(OGS_LOG_ERROR, errno, "Native SGW-U startup failed");
    sgwu_native_stop();
    return OGS_ERROR;
}

void sgwu_native_stop(void)
{
    unsigned int i, j;

    glbx_dp_pool_stop(&native.pool);
    for (i = 0; i < native.count; i++) {
        struct relay_worker *worker = native.workers[i];
        char summary[256];
        int used = 0;

        drain_worker(worker, RING_SIZE);
        for (j = 0; j < N_COUNTS && used < (int)sizeof(summary); j++)
            used += snprintf(summary + used, sizeof(summary) - used, " %s %llu",
                    count_name[j], (unsigned long long)worker->counts[j]);
        ogs_info("SGW-U relay worker %u:%s", i, summary);
        free(worker);
        native.workers[i] = NULL;
    }
    native.count = 0;
    if (native.poll) {
        ogs_pollset_remove(native.poll);
        native.poll = NULL;
    }
    glbx_dp_pool_close(&native.pool);
    sgwu_dp_state_free(native.state);
    native.state = NULL;
}
