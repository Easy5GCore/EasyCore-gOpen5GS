/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "relay.h"
#include "state.h"
#include "glbx-dataplane.h"

#include <limits.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

/*
 * Threads. Each worker owns one socket of the reuseport group. It relays
 * the G-PDUs of compiled tunnels and queues every other packet on its
 * exception ring in arrival order, then stops reading until the owner has
 * drained that ring.
 *
 * The owner is the SGW-U main thread. It enters this file only from the
 * top of its event loop, so none of these runs inside another:
 *   drain_native_events()     a worker kicked: relay its exceptions and
 *                             release held End Markers
 *   release_timer()           held End Markers are still waiting
 *   sgwu_native_before_update() ... sgwu_native_after_update()
 *                             the PFCP barrier in sxa-handler.c and pfcp-sm.c
 *   sgwu_native_hold_end_marker()
 *                             only queues the marker and kicks
 * Exception packets re-enter the reference path, _gtpv1_u_recv_one(),
 * which never calls back into a drain.
 */

#define RING_SIZE 128
#define PACKET_SPACE OGS_MAX_PKT_LEN
/* How long End Markers wait for the workers' transmit queues. */
#define TRANSMIT_WAIT_MSEC 10
/* How often held End Markers are rechecked, and how long one may wait
 * before it is sent anyway. */
#define MARKER_RECHECK_MSEC 1
#define MARKER_HOLD_MSEC 20
/* How often the worker counters reach the metrics, and how often a worker
 * that dropped packets it could not send is reported in the log. */
#define EXPORT_MSEC 1000
#define REPORT_EXPORTS 10

_Static_assert(GLBX_DP_RING_SIZE_VALID(RING_SIZE),
        "ring slots wrap with the free-running indexes");

/* EXCEPTION counts packets handed to the owner's reference path. DROP
 * counts every packet a worker lost, TX_DROPS those it could not send.
 * TX_BATCH to TX_DROPS mirror glbx_dp_tx_stats_t. */
enum relay_count {
    UPLINK, DOWNLINK, UPLINK_BYTES, DOWNLINK_BYTES, EXCEPTION, DROP,
    RX_BATCH, TX_BATCH, TX_ATTEMPTS, TX_SENT, TX_EAGAIN, TX_EINTR, TX_WAITS,
    TX_WAIT_TIMEOUTS, TX_ERRORS, TX_DROPS, N_COUNTS
};

static const struct {
    const char *name, *metric, *description;
} count_info[N_COUNTS] = {
    {"uplink", "globex5gs_sgwu_relay_uplink_packets",
        "G-PDUs relayed toward the PGW-U by worker"},
    {"downlink", "globex5gs_sgwu_relay_downlink_packets",
        "G-PDUs relayed toward the eNB by worker"},
    {"uplink_bytes", "globex5gs_sgwu_relay_uplink_bytes",
        "Payload bytes relayed toward the PGW-U by worker"},
    {"downlink_bytes", "globex5gs_sgwu_relay_downlink_bytes",
        "Payload bytes relayed toward the eNB by worker"},
    {"exceptions", "globex5gs_sgwu_relay_exception_packets",
        "Packets handed to the reference path by worker"},
    {"drops", "globex5gs_sgwu_relay_drops",
        "Packets lost by worker, transmit drops included"},
    {"receive_batches", "globex5gs_sgwu_relay_receive_batches",
        "Worker GTP-U receive calls"},
    {"transmit_batches", "globex5gs_sgwu_relay_transmit_batches",
        "Worker GTP-U transmit calls"},
    {"transmit_attempts", "globex5gs_sgwu_relay_transmit_attempts",
        "Datagrams a worker offered for sending"},
    {"transmit_sent", "globex5gs_sgwu_relay_transmit_sent",
        "Datagrams the kernel accepted from a worker"},
    {"transmit_eagain", "globex5gs_sgwu_relay_transmit_eagain",
        "Worker transmit calls that found the send buffer full"},
    {"transmit_eintr", "globex5gs_sgwu_relay_transmit_eintr",
        "Worker transmit calls or waits a signal interrupted"},
    {"transmit_waits", "globex5gs_sgwu_relay_transmit_waits",
        "Worker waits for send buffer space"},
    {"transmit_wait_timeouts", "globex5gs_sgwu_relay_transmit_wait_timeouts",
        "Worker waits for send buffer space that ran out"},
    {"transmit_errors", "globex5gs_sgwu_relay_transmit_errors",
        "Datagrams the kernel refused on their own"},
    {"transmit_drops", "globex5gs_sgwu_relay_transmit_drops",
        "Datagrams a worker could not send"},
};

struct exception_packet {
    ogs_sockaddr_t peer;
    unsigned int length;
    uint8_t data[PACKET_SPACE];
};

struct relay_worker {
    unsigned int id;
    int sock;
    /* Worker writes, owner reads: the newest End Marker epoch the worker
     * had seen when a receive found its socket empty. */
    uint64_t drained_epoch;
    /* Owner only: the newest epoch this worker is known to have passed. */
    uint64_t passed_epoch;
    glbx_dp_ring_t exceptions;
    glbx_dp_tx_t tx;
    uint64_t counts[N_COUNTS];
    /* Owner only: what the metrics and the drop report have seen. */
    uint64_t exported[N_COUNTS], reported[N_COUNTS];
    ogs_metrics_inst_t *metrics[N_COUNTS];
    struct exception_packet exception_data[RING_SIZE];
    uint8_t packets[GLBX_DP_MAX_BATCH][PACKET_SPACE];
};

/*
 * An End Marker relayed from the PGW-U. G-PDUs of its tunnel that arrived
 * before it may still be queued on a worker socket, so it is held until
 * every worker has passed its epoch: has found its socket empty since the
 * marker arrived, and relayed what it read before. TS 29.281 clause 7.3.2.
 */
typedef struct held_marker_s {
    ogs_lnode_t lnode;
    uint64_t epoch;
    ogs_time_t deadline;
    ogs_sock_t *sock;
    uint32_t teid;
    ogs_sockaddr_t peer;
    ogs_pkbuf_t *pkbuf;
} held_marker_t;

static struct {
    glbx_dp_pool_t pool;
    struct relay_worker *workers[GLBX_DP_MAX_WORKERS];
    ogs_poll_t *poll;
    sgwu_dp_state_t *state;
    sgwu_native_exception_cb exception;
    const ogs_sock_t *control;
    unsigned int count, receive_batch, transmit_batch;

    /* Owner writes, workers read: the epoch of the newest held marker. */
    uint64_t marker_epoch;
    ogs_list_t held_markers;
    ogs_timer_t *marker_timer;

    ogs_timer_t *export_timer;
    unsigned int exports;
} native = {.pool = GLBX_DP_POOL_INITIALIZER};

/* A Prometheus metric cannot be unregistered, so the metrics outlive a
 * stopped relay and its next start adds to them. The metrics context
 * frees them. */
static struct {
    bool created;
    ogs_metrics_spec_t *spec[N_COUNTS];
    ogs_metrics_inst_t *inst[GLBX_DP_MAX_WORKERS][N_COUNTS];
} metrics;

static void create_metrics(unsigned int workers)
{
    const char *labels[] = {"worker"};
    unsigned int i, j;

    if (!metrics.created) {
        for (j = 0; j < N_COUNTS; j++)
            metrics.spec[j] = ogs_metrics_spec_new(ogs_metrics_self(),
                    OGS_METRICS_METRIC_TYPE_COUNTER, count_info[j].metric,
                    count_info[j].description, 0, 1, labels, NULL);
        metrics.created = true;
    }
    for (i = 0; i < workers; i++) {
        char label[12];
        const char *values[] = {label};

        snprintf(label, sizeof(label), "%u", i);
        for (j = 0; j < N_COUNTS; j++) {
            if (metrics.spec[j] && !metrics.inst[i][j])
                metrics.inst[i][j] =
                    ogs_metrics_inst_new(metrics.spec[j], 1, values);
        }
    }
}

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
    glbx_dp_tx_stats_t tx = {0};
    unsigned int i;

    if (!size)
        return;
    glbx_dp_send_batch(&worker->tx, messages, size, &tx);
    count[TX_BATCH] += tx.calls;
    count[TX_ATTEMPTS] += tx.attempts;
    count[TX_SENT] += tx.sent;
    count[TX_EAGAIN] += tx.eagain;
    count[TX_EINTR] += tx.eintr;
    count[TX_WAITS] += tx.waits;
    count[TX_WAIT_TIMEOUTS] += tx.wait_timeouts;
    count[TX_ERRORS] += tx.errors;
    count[TX_DROPS] += tx.dropped;
    for (i = 0; i < size; i++) {
        bool uplink = direction[i] == SGWU_DP_UPLINK;

        if (!messages[i].msg_len) {
            count[DROP]++;
            continue;
        }
        count[uplink ? UPLINK : DOWNLINK]++;
        count[uplink ? UPLINK_BYTES : DOWNLINK_BYTES] +=
            messages[i].msg_len - OGS_GTPV1U_HEADER_LEN;
    }
}

/* Returns the number of datagrams read. Fewer than the receive batch means
 * the socket was empty. */
static unsigned int relay_batch(struct relay_worker *worker,
        const sgwu_dp_state_t *state, uint64_t count[])
{
    struct mmsghdr in[GLBX_DP_MAX_BATCH] = {0}, out[GLBX_DP_MAX_BATCH] = {0};
    struct iovec iov_in[GLBX_DP_MAX_BATCH], iov_out[GLBX_DP_MAX_BATCH];
    ogs_sockaddr_t peers[GLBX_DP_MAX_BATCH];
    unsigned int direction[GLBX_DP_MAX_BATCH];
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
        return 0;
    }

    for (i = 0; i < received; i++) {
        uint8_t *data = worker->packets[i];
        unsigned int length = in[i].msg_len, header;
        const sgwu_dp_tunnel_t *tunnel;
        uint32_t teid, wire;

        /* The reference receive loop never passes on an empty datagram and
         * its handler asserts a non-empty buffer. Steering sends one to the
         * control socket, but a worker socket can still queue one in the
         * moment before the steering program is attached. */
        if ((in[i].msg_hdr.msg_flags & MSG_TRUNC) || !length ||
                length > PACKET_SPACE) {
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
    return (unsigned int)received;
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
        uint64_t epoch;
        unsigned int received = 0;
        bool drained;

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
        /* Read the epoch before receiving: an empty socket then proves
         * that every G-PDU queued ahead of that marker has been read. */
        epoch = __atomic_load_n(&native.marker_epoch, __ATOMIC_ACQUIRE);
        if (fds[0].revents & (POLLIN | POLLERR))
            received = relay_batch(worker, native.state, count);
        add_counts(worker, count);
        drained = received < native.receive_batch && epoch !=
            __atomic_load_n(&worker->drained_epoch, __ATOMIC_RELAXED);
        if (drained)
            __atomic_store_n(&worker->drained_epoch, epoch, __ATOMIC_RELEASE);
        if (count[EXCEPTION] || drained)
            glbx_dp_kick(&native.pool);
        glbx_dp_batch_end(&native.pool, worker->id);
    }
    return NULL;
}

/* Relay up to limit exception packets on the reference path. */
static void drain_worker(struct relay_worker *worker, unsigned int limit)
{
    unsigned int tail, i, head;

    head = glbx_dp_ring_peek(&worker->exceptions, &tail);
    for (i = 0; tail != head && i < limit; tail++, i++) {
        const struct exception_packet *packet =
            &worker->exception_data[tail % RING_SIZE];

        native.exception(packet->data, packet->length, &packet->peer);
    }
    glbx_dp_ring_release(&worker->exceptions, tail);
}

/*
 * Whether the worker has passed every held marker up to epoch. A worker
 * that reported an empty socket since has. So has an idle one, which will
 * not receive again to report it: its socket is empty, it is in no batch
 * and its exception ring has been drained.
 */
static bool worker_passed(struct relay_worker *worker, uint64_t epoch)
{
    struct pollfd socket_queue = {worker->sock, POLLIN, 0};
    uint64_t drained = __atomic_load_n(&worker->drained_epoch,
            __ATOMIC_ACQUIRE);

    worker->passed_epoch = ogs_max(worker->passed_epoch, drained);
    /* Exceptions read before the report precede the marker too. */
    drain_worker(worker, RING_SIZE);
    if (worker->passed_epoch >= epoch)
        return true;
    if (poll(&socket_queue, 1, 0) != 0)
        return false;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (glbx_dp_busy(&native.pool, worker->id) ||
            glbx_dp_ring_ready(&worker->exceptions))
        return false;
    worker->passed_epoch = epoch;
    return true;
}

static void send_held_marker(held_marker_t *marker)
{
    ogs_list_remove(&native.held_markers, marker);
    ogs_gtp_send_with_teid(marker->sock, marker->pkbuf, marker->teid,
            &marker->peer);
    ogs_pkbuf_free(marker->pkbuf);
    ogs_free(marker);
}

/* Send, oldest first, every held marker that all workers have passed or
 * that has waited too long. */
static void release_markers(void)
{
    held_marker_t *marker;
    uint64_t newest = native.marker_epoch, passed = newest;
    ogs_time_t now = ogs_get_monotonic_time();
    unsigned int i;

    if (!ogs_list_first(&native.held_markers))
        return;
    for (i = 0; i < native.count; i++) {
        if (!worker_passed(native.workers[i], newest))
            passed = ogs_min(passed, native.workers[i]->passed_epoch);
    }

    marker = ogs_list_first(&native.held_markers);
    if (marker->epoch <= passed || now >= marker->deadline) {
        if (marker->epoch > passed)
            ogs_warn("SGW-U relay workers are still busy after %d ms, "
                    "sending a held End Marker anyway", MARKER_HOLD_MSEC);
        /* Their last G-PDUs may still wait in a transmit queue. */
        glbx_dp_pause(&native.pool);
        sgwu_native_wait_transmitted();
        while (marker && (marker->epoch <= passed || now >= marker->deadline)) {
            held_marker_t *next = ogs_list_next(marker);

            send_held_marker(marker);
            marker = next;
        }
        glbx_dp_resume(&native.pool);
    }
    if (ogs_list_first(&native.held_markers))
        ogs_timer_start(native.marker_timer,
                ogs_time_from_msec(MARKER_RECHECK_MSEC));
}

static void release_timer(void *unused)
{
    release_markers();
}

static void drain_native_events(short when, ogs_socket_t fd, void *unused)
{
    unsigned int i;
    bool more = false;

    if (!glbx_dp_clear_kicks(&native.pool))
        return;
    for (i = 0; i < native.count; i++) {
        drain_worker(native.workers[i], GLBX_DP_MAX_BATCH);
        if (glbx_dp_ring_ready(&native.workers[i]->exceptions))
            more = true;
    }
    if (more)
        glbx_dp_kick(&native.pool);
    release_markers();
}

static uint64_t load_count(struct relay_worker *worker, unsigned int i)
{
    return __atomic_load_n(&worker->counts[i], __ATOMIC_RELAXED);
}

/* Name a worker that had to drop packets it could not send, at most once
 * per report interval, with what its transmit side saw meanwhile. */
static void report_transmit_drops(struct relay_worker *worker)
{
    uint64_t now[N_COUNTS];
    unsigned int i;

    for (i = TX_BATCH; i <= TX_DROPS; i++)
        now[i] = load_count(worker, i);
    if (now[TX_DROPS] != worker->reported[TX_DROPS])
        ogs_warn("SGW-U relay worker %u could not send %llu of %llu "
                "datagrams in %d s: send buffer full %llu times, "
                "%llu of %llu waits ran out, %llu refused, "
                "transmit_wait_us %u",
                worker->id,
                (unsigned long long)(now[TX_DROPS] -
                    worker->reported[TX_DROPS]),
                (unsigned long long)(now[TX_ATTEMPTS] -
                    worker->reported[TX_ATTEMPTS]),
                EXPORT_MSEC * REPORT_EXPORTS / 1000,
                (unsigned long long)(now[TX_EAGAIN] -
                    worker->reported[TX_EAGAIN]),
                (unsigned long long)(now[TX_WAIT_TIMEOUTS] -
                    worker->reported[TX_WAIT_TIMEOUTS]),
                (unsigned long long)(now[TX_WAITS] -
                    worker->reported[TX_WAITS]),
                (unsigned long long)(now[TX_ERRORS] -
                    worker->reported[TX_ERRORS]),
                worker->tx.wait_usec);
    for (i = TX_BATCH; i <= TX_DROPS; i++)
        worker->reported[i] = now[i];
}

static void export_counts(void *unused)
{
    bool report = ++native.exports >= REPORT_EXPORTS;
    unsigned int i, j;

    for (i = 0; i < native.count; i++) {
        struct relay_worker *worker = native.workers[i];

        for (j = 0; j < N_COUNTS; j++) {
            uint64_t total = load_count(worker, j);

            while (worker->metrics[j] && total != worker->exported[j]) {
                int delta = ogs_min(total - worker->exported[j],
                        (uint64_t)INT_MAX);

                ogs_metrics_inst_add(worker->metrics[j], delta);
                worker->exported[j] += delta;
            }
        }
        if (report)
            report_transmit_drops(worker);
    }
    if (report)
        native.exports = 0;
    ogs_timer_start(native.export_timer, ogs_time_from_msec(EXPORT_MSEC));
}

int sgwu_native_resolve_workers(void)
{
    glbx_dp_io_config_t *io = &sgwu_self()->io;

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
    ogs_assert(glbx_dp_paused(&native.pool));
    next = sgwu_dp_state_build(native.control);
    if (!next)
        ogs_error("Native SGW-U table allocation failed, "
                "using exception forwarding until rebuild");
    sgwu_dp_state_free(native.state);
    native.state = next;
    glbx_dp_resume(&native.pool);
}

void sgwu_native_hold_end_marker(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *pkbuf)
{
    ogs_pfcp_far_t *far = pdr->far;
    ogs_gtp_node_t *gnode = far ? far->gnode : NULL;
    held_marker_t *marker;

    /* The checks ogs_pfcp_send_gtpu() makes, applied now: the marker
     * leaves on the path its tunnel used when it arrived. */
    if (!native.count || !far || far->dst_if == OGS_PFCP_INTERFACE_UNKNOWN ||
            !gnode || !gnode->sock) {
        ogs_pfcp_send_gtpu(pdr, pkbuf);
        return;
    }
    marker = ogs_calloc(1, sizeof(*marker));
    if (!marker) {
        ogs_error("Cannot hold an End Marker, sending it now");
        ogs_pfcp_send_gtpu(pdr, pkbuf);
        return;
    }
    marker->epoch = native.marker_epoch + 1;
    marker->deadline = ogs_get_monotonic_time() +
        ogs_time_from_msec(MARKER_HOLD_MSEC);
    marker->sock = gnode->sock;
    marker->teid = far->outer_header_creation.teid;
    marker->peer = gnode->addr;
    marker->pkbuf = pkbuf;
    ogs_list_add(&native.held_markers, marker);
    __atomic_store_n(&native.marker_epoch, marker->epoch, __ATOMIC_RELEASE);
    /* Release from the event loop, never from inside a drain. */
    glbx_dp_kick(&native.pool);
}

int sgwu_native_start(ogs_sock_t *const sockets[], ogs_sock_t *control,
        sgwu_native_exception_cb exception)
{
    const glbx_dp_io_config_t *io = &sgwu_self()->io;
    unsigned int i;

    native.exception = exception;
    native.control = control;
    native.receive_batch = io->receive_batch;
    native.transmit_batch = io->transmit_batch;
    if (glbx_dp_pool_open(&native.pool) != OGS_OK)
        goto fail;
    native.poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN,
            native.pool.notify, drain_native_events, NULL);
    native.marker_timer = ogs_timer_add(ogs_app()->timer_mgr,
            release_timer, NULL);
    native.export_timer = ogs_timer_add(ogs_app()->timer_mgr,
            export_counts, NULL);
    if (!native.poll || !native.marker_timer || !native.export_timer)
        goto fail;
    create_metrics(io->workers);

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
        worker->tx.fd = worker->sock;
        worker->tx.batch = io->transmit_batch;
        worker->tx.wait_usec = io->transmit_wait_us;
        memcpy(worker->metrics, metrics.inst[i], sizeof(worker->metrics));
        if (glbx_dp_pool_spawn(&native.pool, i, "glbx-relay",
                    io->affinity_count ? (int)io->cpu_affinity[i] : -1,
                    relay_main, worker) != OGS_OK)
            goto fail;
    }

    native.state = sgwu_dp_state_build(control);
    if (!native.state)
        goto fail;
    glbx_dp_resume(&native.pool);
    ogs_timer_start(native.export_timer, ogs_time_from_msec(EXPORT_MSEC));
    ogs_info("SGW-U native relay backend, workers %u, GTP-U reuseport "
            "sockets %u, receive batch %u, transmit batch %u, "
            "transmit wait %u us",
            io->workers, io->workers + 1, io->receive_batch,
            io->transmit_batch, io->transmit_wait_us);
    return OGS_OK;

fail:
    ogs_log_message(OGS_LOG_ERROR, errno, "Native SGW-U startup failed");
    sgwu_native_stop();
    return OGS_ERROR;
}

void sgwu_native_stop(void)
{
    held_marker_t *marker, *next;
    unsigned int i, j;

    glbx_dp_pool_stop(&native.pool);
    for (i = 0; i < native.count; i++)
        drain_worker(native.workers[i], RING_SIZE);
    /* The workers have exited, so nothing they relayed can follow. */
    ogs_list_for_each_safe(&native.held_markers, next, marker)
        send_held_marker(marker);
    if (native.marker_timer) {
        ogs_timer_delete(native.marker_timer);
        native.marker_timer = NULL;
    }
    if (native.export_timer) {
        ogs_timer_delete(native.export_timer);
        native.export_timer = NULL;
    }
    native.exports = 0;
    for (i = 0; i < native.count; i++) {
        struct relay_worker *worker = native.workers[i];
        char summary[512];
        int used = 0;

        for (j = 0; j < N_COUNTS && used < (int)sizeof(summary); j++)
            used += snprintf(summary + used, sizeof(summary) - used, " %s %llu",
                    count_info[j].name, (unsigned long long)worker->counts[j]);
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
