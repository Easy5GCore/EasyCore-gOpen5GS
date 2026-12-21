/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "worker.h"
#include "state.h"
#include "n6-steering.h"
#include "ogs-tun.h"
#include "glbx-dataplane.h"

#include <fcntl.h>
#include <limits.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define RING_SIZE 128
/* How long End Markers wait for the workers' transmit queues. */
#define TRANSMIT_WAIT_MSEC 10
#define PACKET_SPACE (OGS_MAX_PKT_LEN - OGS_TUN_MAX_HEADROOM)
#define ACCOUNT_INTERVAL 20
#define QFI_COUNT 64

/* DROP counts every packet a worker lost, TX_DROPS those it could not
 * send on N3. TX_ATTEMPTS to TX_DROPS mirror glbx_dp_tx_stats_t. */
enum native_metric {
    UPLINK, DOWNLINK, FALLBACK, DROP, RX_BATCH, TX_BATCH, ACCOUNT_STALL,
    UPLINK_BYTES, DOWNLINK_BYTES, TX_ATTEMPTS, TX_SENT, TX_EAGAIN, TX_EINTR,
    TX_WAITS, TX_WAIT_TIMEOUTS, TX_ERRORS, TX_DROPS, N_METRICS
};

static const struct {
    const char *name, *description;
} metric_info[N_METRICS] = {
    {"globex5gs_upf_native_uplink_packets", "Packets written to N6 by worker"},
    {"globex5gs_upf_native_downlink_packets", "Packets sent on N3 by worker"},
    {"globex5gs_upf_native_fallback_packets", "Packets queued for exceptional forwarding"},
    {"globex5gs_upf_native_drops", "Local worker packet drops"},
    {"globex5gs_upf_native_receive_batches", "Worker GTP-U receive calls"},
    {"globex5gs_upf_native_transmit_batches", "Worker GTP-U transmit calls"},
    {"globex5gs_upf_native_accounting_stalls", "Worker accounting queue backpressure events"},
    {"globex5gs_upf_native_uplink_bytes", "Inner bytes written to N6 by worker"},
    {"globex5gs_upf_native_downlink_bytes", "Inner bytes sent on N3 by worker"},
    {"globex5gs_upf_native_transmit_attempts", "Datagrams a worker offered for sending on N3"},
    {"globex5gs_upf_native_transmit_sent", "Datagrams the kernel accepted from a worker on N3"},
    {"globex5gs_upf_native_transmit_eagain", "Worker N3 transmit calls that found the send buffer full"},
    {"globex5gs_upf_native_transmit_eintr", "Worker N3 transmit calls or waits a signal interrupted"},
    {"globex5gs_upf_native_transmit_waits", "Worker waits for N3 send buffer space"},
    {"globex5gs_upf_native_transmit_wait_timeouts", "Worker waits for N3 send buffer space that ran out"},
    {"globex5gs_upf_native_transmit_errors", "Datagrams the kernel refused on their own"},
    {"globex5gs_upf_native_transmit_drops", "Datagrams a worker could not send on N3"},
};

_Static_assert(GLBX_DP_RING_SIZE_VALID(RING_SIZE),
        "ring slots wrap with the free-running indexes");

struct exception_packet {
    ogs_sockaddr_t peer;
    unsigned int direction, length;
    uint8_t data[PACKET_SPACE];
};

struct usage_delta {
    size_t session;
    unsigned int bytes, first, packets;
};

struct usage_batch {
    unsigned int direction, count, packets;
    ogs_time_t time;
    uint16_t sizes[GLBX_DP_MAX_BATCH];
    struct usage_delta deltas[GLBX_DP_MAX_BATCH];
};

struct native_worker {
    unsigned int id;
    int n3, tun;
    glbx_dp_ring_t exceptions, accounting;
    glbx_dp_tx_t tx;
    uint64_t counts[N_METRICS], exported[N_METRICS];
    /* Control thread only: transmit counters at the last drop report. */
    uint64_t reported[N_METRICS];
    ogs_metrics_inst_t *metrics[N_METRICS];
    /* The standard N3 counters (fivegs_ep_n3_gtp_*) for the packets this
     * worker forwards; exception packets are counted by gtp-path.c. The
     * worker is the only writer and the control thread the only reader. */
    uint64_t n3_packets[UPF_DP_DIRECTION_COUNT];
    uint64_t n3_volume[UPF_DP_DIRECTION_COUNT][QFI_COUNT];
    uint64_t n3_packets_exported[UPF_DP_DIRECTION_COUNT];
    uint64_t n3_volume_exported[UPF_DP_DIRECTION_COUNT][QFI_COUNT];
    struct exception_packet exception_data[RING_SIZE];
    struct usage_batch accounting_data[RING_SIZE];
    uint8_t packets[GLBX_DP_MAX_BATCH][OGS_MAX_PKT_LEN];
};

static struct {
    glbx_dp_pool_t pool;
    struct native_worker *workers[GLBX_DP_MAX_WORKERS];
    ogs_metrics_spec_t *spec[N_METRICS];
    ogs_timer_t *timer;
    ogs_poll_t *poll;
    upf_dp_state_t *state;
    upf_native_exception_cb exception;
    ogs_pfcp_dev_t *dev;
    unsigned int count, ticks, exports, receive_batch, transmit_batch;
    bool steering_attached;
} native = {.pool = GLBX_DP_POOL_INITIALIZER};

struct ip_view {
    const uint8_t *source, *dest;
    int family;
};

static unsigned int read_be16(const uint8_t *data)
{
    return (unsigned int)data[0] << 8 | data[1];
}

/* Only complete, unfragmented TCP/UDP with no IP options or IPv6 extension
 * headers qualify. Other traffic goes to the established classifier. */
static bool parse_ip(const uint8_t *data, unsigned int length, struct ip_view *ip)
{
    unsigned int protocol, header;

    if (length >= 20 && data[0] == 0x45 && data[16] < 224 &&
            data[16] != 0 && !(read_be16(data + 6) & 0xbfff) &&
            read_be16(data + 2) == length) {
        ip->family = AF_INET;
        ip->source = data + 12;
        ip->dest = data + 16;
        protocol = data[9];
        header = 20;
    } else if (length >= 40 && (data[0] >> 4) == 6 &&
            data[24] != 0xff && read_be16(data + 4) == length - 40 &&
            !(data[8] == 0xfe && (data[9] & 0xc0) == 0x80) &&
            !(data[24] == 0xfe && (data[25] & 0xc0) == 0x80)) {
        ip->family = AF_INET6;
        ip->source = data + 8;
        ip->dest = data + 24;
        protocol = data[6];
        header = 40;
    } else
        return false;

    if (protocol == IPPROTO_UDP)
        return length - header >= 8 &&
            read_be16(data + header + 4) == length - header;
    if (protocol == IPPROTO_TCP && length - header >= 20) {
        unsigned int tcp_header = (data[header + 12] >> 4) * 4;
        return tcp_header >= 20 && tcp_header <= length - header;
    }
    return false;
}

static unsigned int parse_gpdu(const uint8_t *data, unsigned int length,
        uint32_t *teid, uint8_t *qfi)
{
    uint32_t wire;

    if (length <= 8 || data[1] != OGS_GTPU_MSGTYPE_GPDU ||
            read_be16(data + 2) != length - 8)
        return 0;

    memcpy(&wire, data + 4, sizeof(wire));
    *teid = be32toh(wire);
    *qfi = 0;
    if (data[0] == 0x30)
        return 8;

    if (length > 16 && data[0] == 0x34 &&
            data[11] == OGS_GTP2_EXTENSION_HEADER_TYPE_PDU_SESSION_CONTAINER &&
            data[12] == 1 && data[13] == 0x10 &&
            !(data[14] & 0xc0) && data[15] == 0) {
        *qfi = data[14];
        return 16;
    }
    return 0;
}

static unsigned int build_gpdu(uint8_t *data, unsigned int length,
        uint32_t teid, uint8_t qfi)
{
    unsigned int header = qfi ? 16 : 8;
    uint8_t *gtp = data - header;
    uint32_t wire = htobe32(teid);
    unsigned int payload = length + header - 8;

    memset(gtp, 0, header);
    gtp[0] = qfi ? 0x34 : 0x30;
    gtp[1] = OGS_GTPU_MSGTYPE_GPDU;
    gtp[2] = payload >> 8;
    gtp[3] = payload & 0xff;
    memcpy(gtp + 4, &wire, sizeof(wire));
    if (qfi) {
        gtp[11] = OGS_GTP2_EXTENSION_HEADER_TYPE_PDU_SESSION_CONTAINER;
        gtp[12] = 1;
        gtp[14] = qfi;
    }
    return header;
}

static void enqueue_exception(struct native_worker *worker,
        unsigned int direction, const uint8_t *data, unsigned int length,
        const ogs_sockaddr_t *peer, uint64_t count[])
{
    struct exception_packet *packet;
    unsigned int slot;

    if (!glbx_dp_ring_reserve(&worker->exceptions, RING_SIZE, &slot)) {
        count[DROP]++;
        return;
    }

    packet = &worker->exception_data[slot];
    if (peer)
        packet->peer = *peer;
    packet->direction = direction;
    packet->length = length;
    memcpy(packet->data, data, length);
    glbx_dp_ring_publish(&worker->exceptions);
    count[FALLBACK]++;
}

/* Reserve a slot before reading so pressure cannot lose usage for forwarded
 * packets. The consumer releases entries only after merging them. */
static struct usage_batch *reserve_usage(struct native_worker *worker,
        unsigned int direction, uint64_t count[])
{
    unsigned int slot;
    struct usage_batch *usage;

    if (!glbx_dp_ring_reserve(&worker->accounting, RING_SIZE, &slot)) {
        count[ACCOUNT_STALL]++;
        glbx_dp_kick(&native.pool);
        return NULL;
    }
    usage = &worker->accounting_data[slot];
    usage->direction = direction;
    usage->count = 0;
    usage->packets = 0;
    return usage;
}

static void add_usage(struct usage_batch *usage, const upf_dp_state_t *state,
        const upf_dp_session_t *sess, unsigned int size)
{
    struct usage_delta *delta;
    size_t index = sess - state->sessions;

    if (!sess->urr_count[usage->direction])
        return;

    if (usage->count && usage->deltas[usage->count - 1].session == index) {
        delta = &usage->deltas[usage->count - 1];
        delta->bytes += size;
        delta->packets++;
    } else {
        delta = &usage->deltas[usage->count++];
        delta->session = index;
        delta->bytes = size;
        delta->first = usage->packets;
        delta->packets = 1;
    }
    usage->sizes[usage->packets++] = size;
}

/* Single writer: a relaxed load and store, no locked instruction. */
static void count_n3(struct native_worker *worker, unsigned int direction,
        uint8_t qfi, unsigned int bytes)
{
    uint64_t *packets = &worker->n3_packets[direction];
    uint64_t *volume = &worker->n3_volume[direction][qfi % QFI_COUNT];

    __atomic_store_n(packets,
            __atomic_load_n(packets, __ATOMIC_RELAXED) + 1, __ATOMIC_RELAXED);
    __atomic_store_n(volume,
            __atomic_load_n(volume, __ATOMIC_RELAXED) + bytes, __ATOMIC_RELAXED);
}

static void commit_usage(struct native_worker *worker, struct usage_batch *usage)
{
    if (usage->count) {
        usage->time = ogs_time_now();
        glbx_dp_ring_publish(&worker->accounting);
    }
}

static bool same_subnet(const uint8_t *addr, const uint8_t *network,
        const uint8_t *mask, unsigned int length)
{
    for (; length; length--, addr++, network++, mask++)
        if ((*addr & *mask) != *network)
            return false;
    return true;
}

static void receive_n3(struct native_worker *worker,
        const upf_dp_state_t *state, uint64_t count[])
{
    struct mmsghdr messages[GLBX_DP_MAX_BATCH] = {0};
    struct iovec iov[GLBX_DP_MAX_BATCH];
    ogs_sockaddr_t peers[GLBX_DP_MAX_BATCH] = {0};
    struct usage_batch *usage = reserve_usage(worker, UPF_DP_UPLINK, count);
    int i, received;
    bool defer = false;

    if (!usage)
        return;

    for (i = 0; i < (int)native.receive_batch; i++) {
        iov[i].iov_base = worker->packets[i];
        iov[i].iov_len = PACKET_SPACE;
        messages[i].msg_hdr.msg_iov = &iov[i];
        messages[i].msg_hdr.msg_iovlen = 1;
        messages[i].msg_hdr.msg_name = &peers[i].sa;
        messages[i].msg_hdr.msg_namelen = sizeof(peers[i].ss);
    }
    count[RX_BATCH]++;
    received = recvmmsg(worker->n3, messages, native.receive_batch, MSG_DONTWAIT, NULL);
    if (received < 0) {
        if (errno != EAGAIN && errno != EINTR)
            count[DROP]++;
        return;
    }

    for (i = 0; i < received; i++) {
        const uint8_t *data = worker->packets[i];
        const upf_dp_session_t *sess;
        unsigned int length = messages[i].msg_len;
        unsigned int header, ip_length, addr_size;
        uint32_t teid;
        uint8_t qfi;
        struct ip_view ip;

        if ((messages[i].msg_hdr.msg_flags & MSG_TRUNC) || length > PACKET_SPACE) {
            count[DROP]++;
            continue;
        }

        header = parse_gpdu(data, length, &teid, &qfi);
        if (defer || !header || !state ||
                !parse_ip(data + header, length - header, &ip) ||
                !(sess = upf_dp_lookup_teid(state, teid)) ||
                (sess->uplink_qfi && sess->uplink_qfi != qfi) ||
                !ogs_sockaddr_is_equal_addr(&peers[i], &sess->peer))
            goto exception;

        if (ip.family == AF_INET) {
            addr_size = OGS_IPV4_LEN;
            if (sess->dev4 != native.dev ||
                    same_subnet(ip.dest, sess->subnet4, sess->mask4, OGS_IPV4_LEN))
                goto exception;
        } else {
            addr_size = OGS_IPV6_DEFAULT_PREFIX_LEN / 8;
            if (sess->dev6 != native.dev ||
                    same_subnet(ip.dest, sess->subnet6, sess->mask6, OGS_IPV6_LEN))
                goto exception;
        }

        ip_length = length - header;
        /* Counted on receipt, as the reference path does, before the
         * source address check. */
        count_n3(worker, UPF_DP_UPLINK, qfi, ip_length);

        if (memcmp(ip.source, ip.family == AF_INET ? sess->ipv4 : sess->ipv6, addr_size)) {
            count[DROP]++;
            continue;
        }

        /* The reference counts classified packets before attempting egress. */
        add_usage(usage, state, sess, ip_length);
        if (write(worker->tun, data + header, ip_length) == (ssize_t)ip_length) {
            count[UPLINK]++;
            count[UPLINK_BYTES] += ip_length;
        } else
            count[DROP]++;
        continue;

exception:
        /* Keep the remainder in receive order on the same owner queue. */
        defer = true;
        enqueue_exception(worker, UPF_DP_UPLINK, data, length, &peers[i], count);
    }
    commit_usage(worker, usage);
}

static void transmit_n3(struct native_worker *worker, struct mmsghdr messages[],
        unsigned int size, uint64_t count[])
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
        const uint8_t *gtp = messages[i].msg_hdr.msg_iov->iov_base;

        if (!messages[i].msg_len) {
            count[DROP]++;
            continue;
        }
        /* build_gpdu() adds the PDU Session Container for 5GC flows. */
        count[DOWNLINK]++;
        count[DOWNLINK_BYTES] += messages[i].msg_len -
            ((gtp[0] & OGS_GTPU_FLAGS_E) ?
                OGS_GTPV1U_5GC_HEADER_LEN : OGS_GTPV1U_HEADER_LEN);
    }
}

static void receive_n6(struct native_worker *worker,
        const upf_dp_state_t *state, uint64_t count[])
{
    struct mmsghdr messages[GLBX_DP_MAX_BATCH] = {0};
    struct iovec iov[GLBX_DP_MAX_BATCH];
    struct usage_batch *usage = reserve_usage(worker, UPF_DP_DOWNLINK, count);
    unsigned int i, queued = 0;
    bool defer = false;

    if (!usage)
        return;

    for (i = 0; i < native.transmit_batch; i++) {
        uint8_t *data = worker->packets[i] + OGS_TUN_MAX_HEADROOM;
        const upf_dp_session_t *sess;
        ssize_t length = read(worker->tun, data, PACKET_SPACE);
        unsigned int header;
        struct ip_view ip;

        if (length <= 0) {
            if (length < 0 && errno != EAGAIN && errno != EINTR)
                count[DROP]++;
            break;
        }

        if (defer || !state || !parse_ip(data, length, &ip) ||
                !(sess = upf_dp_lookup_ip(state, ip.family, ip.dest)) ||
                (ip.family == AF_INET ? sess->dev4 : sess->dev6) != native.dev) {
            transmit_n3(worker, messages, queued, count);
            queued = 0;
            defer = true;
            enqueue_exception(worker, UPF_DP_DOWNLINK, data, length, NULL, count);
            continue;
        }

        add_usage(usage, state, sess, length);
        count_n3(worker, UPF_DP_DOWNLINK, sess->downlink_qfi, length);
        header = build_gpdu(data, length, sess->downlink_teid, sess->downlink_qfi);
        iov[queued].iov_base = data - header;
        iov[queued].iov_len = length + header;
        messages[queued].msg_hdr.msg_iov = &iov[queued];
        messages[queued].msg_hdr.msg_iovlen = 1;
        messages[queued].msg_hdr.msg_name = (void *)&sess->peer.sa;
        messages[queued].msg_hdr.msg_namelen = ogs_sockaddr_len(&sess->peer);
        queued++;
    }

    transmit_n3(worker, messages, queued, count);
    commit_usage(worker, usage);
}

static void *worker_main(void *arg)
{
    struct native_worker *worker = arg;
    struct pollfd fds[] = {
        {worker->n3, POLLIN, 0}, {worker->tun, POLLIN, 0},
        {native.pool.shutdown, POLLIN, 0},
    };

    while (!glbx_dp_stopped(&native.pool)) {
        uint64_t count[N_METRICS] = {0};
        const upf_dp_state_t *state;
        unsigned int i;

        if (glbx_dp_paused(&native.pool)) {
            glbx_dp_idle();
            continue;
        }
        if (glbx_dp_ring_pending(&worker->exceptions)) {
            glbx_dp_idle();
            continue;
        }
        if (poll(fds, OGS_ARRAY_SIZE(fds), -1) <= 0)
            continue;
        /* Leave the shutdown notification readable until all workers exit. */
        if (fds[2].revents & POLLIN)
            break;

        if (!glbx_dp_batch_begin(&native.pool, worker->id))
            continue;

        state = native.state;
        if (fds[0].revents & (POLLIN | POLLERR))
            receive_n3(worker, state, count);
        if (fds[1].revents & POLLIN)
            receive_n6(worker, state, count);

        for (i = 0; i < N_METRICS; i++) {
            if (count[i])
                __atomic_add_fetch(&worker->counts[i], count[i], __ATOMIC_RELAXED);
        }
        if (count[FALLBACK])
            glbx_dp_kick(&native.pool);
        glbx_dp_batch_end(&native.pool, worker->id);
        if (count[ACCOUNT_STALL])
            glbx_dp_idle();
    }
    return NULL;
}

static void drain_worker(struct native_worker *worker, unsigned int limit)
{
    unsigned int tail;
    unsigned int head = glbx_dp_ring_peek(&worker->accounting, &tail);
    unsigned int i, j;

    for (; tail != head; tail++) {
        const struct usage_batch *usage = &worker->accounting_data[tail % RING_SIZE];
        for (i = 0; i < usage->count; i++) {
            const struct usage_delta *delta = &usage->deltas[i];
            const upf_dp_session_t *entry = &native.state->sessions[delta->session];
            upf_sess_t *sess = upf_sess_find_by_upf_n4_seid(entry->seid);

            if (!sess)
                continue;
            for (j = 0; j < entry->urr_count[usage->direction]; j++) {
                ogs_pfcp_urr_t *urr = ogs_pfcp_urr_find(&sess->pfcp,
                        entry->urr_ids[usage->direction][j]);

                if (urr)
                    upf_sess_urr_acc_add_batch(sess, urr, delta->bytes,
                            usage->sizes + delta->first, delta->packets,
                            usage->time, usage->direction == UPF_DP_UPLINK);
            }
        }
    }
    glbx_dp_ring_release(&worker->accounting, tail);

    head = glbx_dp_ring_peek(&worker->exceptions, &tail);
    for (i = 0; tail != head && i < limit; tail++, i++) {
        const struct exception_packet *packet = &worker->exception_data[tail % RING_SIZE];
        native.exception(packet->direction == UPF_DP_UPLINK, packet->data,
                packet->length, &packet->peer);
    }
    glbx_dp_ring_release(&worker->exceptions, tail);
}

static void drain_native_events(short when, ogs_socket_t fd, void *unused)
{
    unsigned int i;
    bool more = false;

    if (!glbx_dp_clear_kicks(&native.pool))
        return;
    for (i = 0; i < native.count; i++) {
        struct native_worker *worker = native.workers[i];

        drain_worker(worker, GLBX_DP_MAX_BATCH);
        if (glbx_dp_ring_ready(&worker->exceptions))
            more = true;
    }
    if (more)
        glbx_dp_kick(&native.pool);
}

/* Takes what a counter gained since the last export, at most INT_MAX. */
static int take_delta(uint64_t total, uint64_t *exported)
{
    int delta = (int)ogs_min(total - *exported, (uint64_t)INT_MAX);

    *exported += delta;
    return delta;
}

static void export_n3(struct native_worker *worker)
{
    static const upf_metric_type_global_t packets[UPF_DP_DIRECTION_COUNT] = {
        [UPF_DP_UPLINK] = UPF_METR_GLOB_CTR_GTP_INDATAPKTN3UPF,
        [UPF_DP_DOWNLINK] = UPF_METR_GLOB_CTR_GTP_OUTDATAPKTN3UPF,
    };
    static const upf_metric_type_by_qfi_t volume[UPF_DP_DIRECTION_COUNT] = {
        [UPF_DP_UPLINK] = UPF_METR_CTR_GTP_INDATAVOLUMEQOSLEVELN3UPF,
        [UPF_DP_DOWNLINK] = UPF_METR_CTR_GTP_OUTDATAVOLUMEQOSLEVELN3UPF,
    };
    unsigned int d, q;
    uint64_t total;
    int delta;

    for (d = 0; d < UPF_DP_DIRECTION_COUNT; d++) {
        total = __atomic_load_n(&worker->n3_packets[d], __ATOMIC_RELAXED);
        while ((delta = take_delta(total, &worker->n3_packets_exported[d])))
            upf_metrics_inst_global_add(packets[d], delta);

        for (q = 0; q < QFI_COUNT; q++) {
            total = __atomic_load_n(&worker->n3_volume[d][q], __ATOMIC_RELAXED);
            while ((delta = take_delta(total, &worker->n3_volume_exported[d][q])))
                upf_metrics_inst_by_qfi_add(q, volume[d], delta);
        }
    }
}

/* Name a worker that had to drop packets it could not send on N3, with
 * what its transmit side saw since the last report. */
static void report_transmit_drops(struct native_worker *worker)
{
    uint64_t now[N_METRICS];
    unsigned int i;

    for (i = TX_ATTEMPTS; i <= TX_DROPS; i++)
        now[i] = __atomic_load_n(&worker->counts[i], __ATOMIC_RELAXED);
    if (now[TX_DROPS] != worker->reported[TX_DROPS])
        ogs_warn("UPF native worker %u could not send %llu of %llu N3 "
                "datagrams: send buffer full %llu times, %llu of %llu "
                "waits ran out, %llu refused, transmit_wait_us %u",
                worker->id,
                (unsigned long long)(now[TX_DROPS] -
                    worker->reported[TX_DROPS]),
                (unsigned long long)(now[TX_ATTEMPTS] -
                    worker->reported[TX_ATTEMPTS]),
                (unsigned long long)(now[TX_EAGAIN] -
                    worker->reported[TX_EAGAIN]),
                (unsigned long long)(now[TX_WAIT_TIMEOUTS] -
                    worker->reported[TX_WAIT_TIMEOUTS]),
                (unsigned long long)(now[TX_WAITS] -
                    worker->reported[TX_WAITS]),
                (unsigned long long)(now[TX_ERRORS] -
                    worker->reported[TX_ERRORS]),
                worker->tx.wait_usec);
    for (i = TX_ATTEMPTS; i <= TX_DROPS; i++)
        worker->reported[i] = now[i];
}

static void collect_native_metrics(void *unused)
{
    unsigned int i, j;
    bool export = ++native.ticks >= 1000 / ACCOUNT_INTERVAL;
    /* Drop reports follow every tenth export. */
    bool report = export && ++native.exports >= 10;

    for (i = 0; i < native.count; i++) {
        struct native_worker *worker = native.workers[i];
        drain_worker(worker, 0);
        if (!export)
            continue;

        export_n3(worker);

        for (j = 0; j < N_METRICS; j++) {
            uint64_t total = __atomic_load_n(&worker->counts[j], __ATOMIC_RELAXED);
            while (total != worker->exported[j]) {
                int delta = ogs_min(total - worker->exported[j], (uint64_t)INT_MAX);
                ogs_metrics_inst_add(worker->metrics[j], delta);
                worker->exported[j] += delta;
            }
        }
        if (report)
            report_transmit_drops(worker);
    }
    if (export)
        native.ticks = 0;
    if (report)
        native.exports = 0;
    ogs_timer_start(native.timer, ogs_time_from_msec(ACCOUNT_INTERVAL));
}

int upf_native_resolve_workers(void)
{
    glbx_dp_io_config_t *io = &upf_self()->io;

    return glbx_dp_resolve_workers(&io->workers, io->cpu_affinity,
            io->affinity_count, "Native UPF");
}

int upf_native_tun_open(const char *name)
{
    struct ifreq request = {0};
    int fd;

    if (strlen(name) >= sizeof(request.ifr_name)) {
        errno = EINVAL;
        return -1;
    }
    strcpy(request.ifr_name, name);
    request.ifr_flags = IFF_TUN | IFF_NO_PI | IFF_MULTI_QUEUE;
    fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (ioctl(fd, TUNSETIFF, &request) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

void upf_native_before_update(void)
{
    unsigned int i;

    if (!native.count)
        return;
    glbx_dp_pause(&native.pool);
    for (i = 0; i < native.count; i++)
        drain_worker(native.workers[i], RING_SIZE);
}

void upf_native_wait_transmitted(void)
{
    ogs_time_t deadline;
    unsigned int i;

    if (!native.count)
        return;
    ogs_assert(glbx_dp_paused(&native.pool));
    deadline = ogs_get_monotonic_time() +
        ogs_time_from_msec(TRANSMIT_WAIT_MSEC);
    for (i = 0; i < native.count; i++) {
        if (!glbx_dp_wait_transmitted(native.workers[i]->n3, deadline)) {
            ogs_warn("Native UPF worker %u is still transmitting after "
                    "%d ms, sending the End Marker anyway",
                    i, TRANSMIT_WAIT_MSEC);
            return;
        }
    }
}

void upf_native_after_update(void)
{
    upf_dp_state_t *next;

    if (!native.count)
        return;
    ogs_assert(glbx_dp_paused(&native.pool));
    next = upf_dp_state_build();
    if (!next)
        ogs_error("Native UPF snapshot allocation failed, using exception forwarding until rebuild");
    upf_dp_state_free(native.state);
    native.state = next;
    glbx_dp_resume(&native.pool);
}

int upf_native_start(ogs_sock_t *const sockets[], ogs_pfcp_dev_t *dev,
        upf_native_exception_cb exception)
{
    const glbx_dp_io_config_t *io = &upf_self()->io;
    const char *labels[] = {"worker"};
    unsigned int i, j;

    native.dev = dev;
    native.exception = exception;
    native.ticks = 0;
    native.exports = 0;
    native.receive_batch = io->receive_batch;
    native.transmit_batch = io->transmit_batch;
    if (glbx_dp_pool_open(&native.pool) != OGS_OK)
        goto fail;
    native.poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN,
            native.pool.notify, drain_native_events, NULL);
    native.timer = ogs_timer_add(ogs_app()->timer_mgr, collect_native_metrics, NULL);
    if (!native.poll || !native.timer)
        goto fail;

    for (j = 0; j < N_METRICS; j++) {
        native.spec[j] = ogs_metrics_spec_new(ogs_metrics_self(),
                OGS_METRICS_METRIC_TYPE_COUNTER, metric_info[j].name,
                metric_info[j].description, 0, 1, labels, NULL);
    }

    for (i = 0; i < io->workers; i++) {
        struct native_worker *worker = NULL;
        int status;
        char label[12];
        const char *values[] = {label};

        status = posix_memalign((void **)&worker, GLBX_DP_CACHE_LINE,
                sizeof(*worker));
        if (status) {
            errno = status;
            goto fail;
        }
        /* The ring and packet buffers are the struct's tail and need no
         * zeroing. */
        memset(worker, 0, offsetof(struct native_worker, exception_data));
        native.workers[i] = worker;
        native.count++;
        worker->id = i;
        worker->n3 = sockets[i]->fd;
        worker->tx.fd = worker->n3;
        worker->tx.batch = io->transmit_batch;
        worker->tx.wait_usec = io->transmit_wait_us;
        worker->tun = i ? upf_native_tun_open(dev->ifname) : dev->fd;
        if (worker->tun < 0)
            goto fail;

        snprintf(label, sizeof(label), "%u", i);
        for (j = 0; j < N_METRICS; j++)
            worker->metrics[j] = ogs_metrics_inst_new(native.spec[j], 1, values);

        if (glbx_dp_pool_spawn(&native.pool, i, "glbx-fwd",
                    io->affinity_count ? (int)io->cpu_affinity[i] : -1,
                    worker_main, worker) != OGS_OK)
            goto fail;
    }

    if (upf_self()->fixed_tun_steering && io->workers > 1) {
        if (upf_n6_attach_steering(dev->fd) != OGS_OK)
            goto fail;
        native.steering_attached = true;
    }
    native.state = upf_dp_state_build();
    if (!native.state)
        goto fail;
    ogs_timer_start(native.timer, ogs_time_from_msec(ACCOUNT_INTERVAL));
    glbx_dp_resume(&native.pool);
    ogs_info("UPF native socket backend, workers %u, N3 reuseport sockets %u, "
            "N6 queues %u on %s, steering %s, receive batch %u, transmit batch %u, "
            "transmit wait %u us",
            io->workers, io->workers + 1, io->workers, dev->ifname,
            native.steering_attached ? "fixed" : io->workers == 1 ? "single-queue" : "kernel",
            io->receive_batch, io->transmit_batch, io->transmit_wait_us);
    if (io->workers > 1 && !native.steering_attached)
        ogs_warn("Native UPF kernel TUN queue selection can reorder a flow");
    return OGS_OK;

fail:
    ogs_log_message(OGS_LOG_ERROR, errno, "Native UPF startup failed");
    upf_native_stop();
    return OGS_ERROR;
}

void upf_native_stop(void)
{
    unsigned int i, j;

    glbx_dp_pool_stop(&native.pool);
    for (i = 0; i < native.count; i++)
        drain_worker(native.workers[i], RING_SIZE);
    if (native.steering_attached) {
        upf_n6_detach_steering(native.dev->fd);
        native.steering_attached = false;
    }
    for (i = 0; i < native.count; i++) {
        struct native_worker *worker = native.workers[i];

        if (i && worker->tun >= 0)
            close(worker->tun);
        free(worker);
    }
    native.count = 0;
    if (native.timer) {
        ogs_timer_delete(native.timer);
        native.timer = NULL;
    }
    if (native.poll) {
        ogs_pollset_remove(native.poll);
        native.poll = NULL;
    }
    for (j = 0; j < N_METRICS; j++) {
        if (native.spec[j]) {
            ogs_metrics_spec_free(native.spec[j]);
            native.spec[j] = NULL;
        }
    }
    glbx_dp_pool_close(&native.pool);
    upf_dp_state_free(native.state);
    native.state = NULL;
}
