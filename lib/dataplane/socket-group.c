/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "socket-group.h"
#include "pool.h"

#include <poll.h>
#include <sys/socket.h>

void glbx_dp_socket_group_close(ogs_sock_t *worker_socks[],
        unsigned int worker_count)
{
    unsigned int i;

    for (i = 0; i < worker_count; i++) {
        if (worker_socks[i]) {
            ogs_sock_destroy(worker_socks[i]);
            worker_socks[i] = NULL;
        }
    }
}

/* Consecutive interrupted calls retried before the rest is dropped. */
#define MAX_INTERRUPTS 4

/*
 * Wait until the socket buffer has room again, or until *deadline, which
 * the first wait of a glbx_dp_send_batch() call sets. Linux reports a UDP
 * socket writable once half its send buffer is free again, so a successful
 * wait is always followed by a send that makes progress.
 */
static bool wait_for_space(glbx_dp_tx_t *tx, ogs_time_t *deadline,
        glbx_dp_tx_stats_t *stats)
{
    struct pollfd socket_space = {tx->fd, POLLOUT, 0};
    ogs_time_t now;

    if (!tx->wait_usec || tx->congested)
        return false;
    now = ogs_get_monotonic_time();
    if (!*deadline)
        *deadline = now + tx->wait_usec;
    stats->waits++;
    while (now < *deadline) {
        ogs_time_t left = *deadline - now;
        struct timespec timeout = {
            .tv_sec = left / OGS_USEC_PER_SEC,
            .tv_nsec = (left % OGS_USEC_PER_SEC) * 1000,
        };
        int ready = ppoll(&socket_space, 1, &timeout, NULL);

        if (ready > 0)
            return (socket_space.revents & POLLOUT) != 0;
        if (ready < 0) {
            if (errno != EINTR)
                return false;
            stats->eintr++;
        }
        now = ogs_get_monotonic_time();
    }
    stats->wait_timeouts++;
    tx->congested = true;
    return false;
}

unsigned int glbx_dp_send_batch(glbx_dp_tx_t *tx, struct mmsghdr *messages,
        unsigned int count, glbx_dp_tx_stats_t *stats)
{
    unsigned int offset = 0, sent_total = 0, interrupts = 0, i;
    ogs_time_t deadline = 0;

    stats->attempts += count;
    while (offset < count) {
        int sent;

        stats->calls++;
        sent = sendmmsg(tx->fd, messages + offset,
                ogs_min(count - offset, tx->batch), MSG_DONTWAIT);
        if (sent > 0) {
            offset += sent;
            sent_total += sent;
            interrupts = 0;
            tx->congested = false;
        } else if (sent == 0) {
            break;
        } else if (errno == EINTR) {
            stats->eintr++;
            if (++interrupts > MAX_INTERRUPTS)
                break;
        } else if (errno == EAGAIN) {
            stats->eagain++;
            if (!wait_for_space(tx, &deadline, stats))
                break;
        } else {
            /* Refused on its own, such as EMSGSIZE: the rest can go. */
            stats->errors++;
            messages[offset++].msg_len = 0;
        }
    }
    for (i = offset; i < count; i++)
        messages[i].msg_len = 0;
    stats->sent += sent_total;
    stats->dropped += count - sent_total;
    return sent_total;
}

#if defined(__linux__) && defined(SO_REUSEPORT) && defined(SO_ATTACH_REUSEPORT_CBPF)
#include <linux/filter.h>
#include <linux/sockios.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "ogs-gtp.h"

/* Log with the core socket domain, which every process installs, rather
 * than the GTP context's. */
#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __ogs_sock_domain

#define GLBX_DP_MAX_INSNS 256
#define HASH_MULTIPLIER 16777619U

enum {
    MEM_HASH,
    MEM_INNER,
    MEM_PORTS,
    MEM_NEXT_EXT,
};

typedef struct glbx_dp_filter_s {
    struct sock_filter insn[GLBX_DP_MAX_INSNS];
    unsigned int count;

    /* Set once the GTP-U header has been read: a failed check from then on
     * concerns the inner packet. */
    bool checking_inner;
    /* Set by mix(): on the branch being emitted, MEM_HASH no longer holds
     * the bare TEID. */
    bool mixed;
    /* GLBX_DP_UNSTEERABLE_BY_TEID: a failed inner check jumps to a TEID-only
     * selection, which build_filter() emits last and points these jumps at. */
    bool unsteerable_by_teid;
    unsigned int teid_jumps[GLBX_DP_MAX_INSNS];
    unsigned int teid_jump_count;
} glbx_dp_filter_t;

static unsigned int emit(glbx_dp_filter_t *filter, uint16_t code, uint32_t k)
{
    unsigned int index = filter->count++;

    ogs_assert(index < OGS_ARRAY_SIZE(filter->insn));
    filter->insn[index] = (struct sock_filter)BPF_STMT(code, k);
    return index;
}

/* Point the true or false branch of the conditional jump at from to the
 * instruction at to. */
static void patch_jump(glbx_dp_filter_t *filter, unsigned int from,
        unsigned int to, bool yes)
{
    ogs_assert(to > from && to - from - 1 <= UINT8_MAX);
    if (yes)
        filter->insn[from].jt = to - from - 1;
    else
        filter->insn[from].jf = to - from - 1;
}

/* Point the unconditional jump at from to the instruction at to. */
static void patch_ja(glbx_dp_filter_t *filter, unsigned int from,
        unsigned int to)
{
    ogs_assert(to > from);
    filter->insn[from].k = to - from - 1;
}

/* The verdict for a packet that fails a check: the control socket, or with
 * GLBX_DP_UNSTEERABLE_BY_TEID and an inner-packet check, a jump to the
 * TEID-only selection. Both are one instruction, so callers can jump over
 * either. */
static void unsteered(glbx_dp_filter_t *filter)
{
    if (filter->checking_inner && filter->unsteerable_by_teid) {
        /* The TEID-only selection reads MEM_HASH as the bare TEID. */
        ogs_assert(!filter->mixed);
        ogs_assert(filter->teid_jump_count <
                OGS_ARRAY_SIZE(filter->teid_jumps));
        filter->teid_jumps[filter->teid_jump_count++] =
            emit(filter, BPF_JMP | BPF_JA, 0);
    } else
        emit(filter, BPF_RET | BPF_K, 0);
}

static void require(glbx_dp_filter_t *filter, uint16_t code, uint32_t k)
{
    filter->insn[emit(filter, BPF_JMP | code, k)].jt = 1;
    unsteered(filter);
}

static void reject(glbx_dp_filter_t *filter, uint16_t code, uint32_t k)
{
    filter->insn[emit(filter, BPF_JMP | code, k)].jf = 1;
    unsteered(filter);
}

/* Leaves X pointing to the inner PDU. OOB classic BPF loads return zero,
 * which is the control socket index, never a drop verdict in reuseport. */
static void emit_gtpu(glbx_dp_filter_t *filter)
{
    unsigned int bare, no_extensions;
    unsigned int end_of_chain[OGS_GTP2_NUM_OF_EXTENSION_HEADER];
    unsigned int i;

    emit(filter, BPF_LD | BPF_B | BPF_ABS, 0);
    emit(filter, BPF_ALU | BPF_AND | BPF_K, 0xf8);
    require(filter, BPF_JEQ | BPF_K,
            (OGS_GTP2_VERSION_1 << 5) | OGS_GTPU_FLAGS_PT);
    emit(filter, BPF_LD | BPF_B | BPF_ABS, 1);
    require(filter, BPF_JEQ | BPF_K, OGS_GTPU_MSGTYPE_GPDU);
    emit(filter, BPF_LD | BPF_W | BPF_ABS, 4);
    reject(filter, BPF_JEQ | BPF_K, 0);
    emit(filter, BPF_ST, MEM_HASH);
    emit(filter, BPF_LD | BPF_H | BPF_ABS, 2);
    emit(filter, BPF_ALU | BPF_ADD | BPF_K, OGS_GTPV1U_HEADER_LEN);
    emit(filter, BPF_MISC | BPF_TAX, 0);
    emit(filter, BPF_LD | BPF_W | BPF_LEN, 0);
    require(filter, BPF_JEQ | BPF_X, 0);

    emit(filter, BPF_LDX | BPF_IMM, OGS_GTPV1U_HEADER_LEN);
    emit(filter, BPF_LD | BPF_B | BPF_ABS, 0);
    emit(filter, BPF_ALU | BPF_AND | BPF_K, 0x07);
    bare = emit(filter, BPF_JMP | BPF_JEQ | BPF_K, 0);
    emit(filter, BPF_LDX | BPF_IMM,
            OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN);
    no_extensions = emit(filter, BPF_JMP | BPF_JSET | BPF_K, OGS_GTPU_FLAGS_E);
    emit(filter, BPF_LD | BPF_B | BPF_ABS,
            OGS_GTPV1U_HEADER_LEN + OGS_GTPV1U_EXTENSION_HEADER_LEN - 1);
    end_of_chain[0] = emit(filter, BPF_JMP | BPF_JEQ | BPF_K, 0);

    /* Match the existing decoder's bounds and accepted extension length. */
    for (i = 1; i < OGS_ARRAY_SIZE(end_of_chain); i++) {
        emit(filter, BPF_LD | BPF_B | BPF_IND, 0);
        require(filter, BPF_JEQ | BPF_K, OGS_GTP2_MAX_EXTENSION_HEADER_LEN / 4);
        emit(filter, BPF_LD | BPF_B | BPF_IND,
                OGS_GTP2_MAX_EXTENSION_HEADER_LEN - 1);
        emit(filter, BPF_ST, MEM_NEXT_EXT);
        emit(filter, BPF_MISC | BPF_TXA, 0);
        emit(filter, BPF_ALU | BPF_ADD | BPF_K, OGS_GTP2_MAX_EXTENSION_HEADER_LEN);
        emit(filter, BPF_MISC | BPF_TAX, 0);
        emit(filter, BPF_LD | BPF_MEM, MEM_NEXT_EXT);
        end_of_chain[i] = emit(filter, BPF_JMP | BPF_JEQ | BPF_K, 0);
    }
    emit(filter, BPF_RET | BPF_K, 0);
    patch_jump(filter, bare, filter->count, true);
    patch_jump(filter, no_extensions, filter->count, false);
    for (i = 0; i < OGS_ARRAY_SIZE(end_of_chain); i++)
        patch_jump(filter, end_of_chain[i], filter->count, true);
}

/* One 32-bit fold for each address word, protocol and transport port pair. */
static void mix(glbx_dp_filter_t *filter)
{
    filter->mixed = true;
    emit(filter, BPF_LDX | BPF_MEM, MEM_HASH);
    emit(filter, BPF_ALU | BPF_XOR | BPF_X, 0);
    emit(filter, BPF_ALU | BPF_MUL | BPF_K, HASH_MULTIPLIER);
    emit(filter, BPF_ST, MEM_HASH);
    emit(filter, BPF_LDX | BPF_MEM, MEM_INNER);
}

static void emit_ip_proto(glbx_dp_filter_t *filter, uint32_t offset)
{
    emit(filter, BPF_LD | BPF_B | BPF_IND, offset);
    filter->insn[emit(filter, BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_TCP)].jt = 2;
    require(filter, BPF_JEQ | BPF_K, IPPROTO_UDP);
    mix(filter);
}

/* A holds the declared inner size. Trailing bytes and truncated PDUs stay on
 * the ordinary path; the main GTP handler retains validation authority. */
static void require_inner_size(glbx_dp_filter_t *filter)
{
    emit(filter, BPF_ALU | BPF_ADD | BPF_X, 0);
    emit(filter, BPF_MISC | BPF_TAX, 0);
    emit(filter, BPF_LD | BPF_W | BPF_LEN, 0);
    require(filter, BPF_JEQ | BPF_X, 0);
    emit(filter, BPF_LDX | BPF_MEM, MEM_INNER);
}

static void emit_ipv4(glbx_dp_filter_t *filter)
{
    /* MF or a nonzero fragment offset sends the entire datagram to socket 0. */
    emit(filter, BPF_LD | BPF_H | BPF_IND, 6);
    reject(filter, BPF_JSET | BPF_K, 0x3fff);
    emit(filter, BPF_LD | BPF_H | BPF_IND, 2);
    require_inner_size(filter);
    emit(filter, BPF_LD | BPF_B | BPF_IND, 0);
    emit(filter, BPF_ALU | BPF_AND | BPF_K, 0x0f);
    require(filter, BPF_JGE | BPF_K, 5);
    emit(filter, BPF_ALU | BPF_LSH | BPF_K, 2);
    emit(filter, BPF_ALU | BPF_ADD | BPF_X, 0);
    emit(filter, BPF_ST, MEM_PORTS);
    emit_ip_proto(filter, 9);
    emit(filter, BPF_LD | BPF_W | BPF_IND, 12);
    mix(filter);
    emit(filter, BPF_LD | BPF_W | BPF_IND, 16);
    mix(filter);
}

static void emit_ipv6(glbx_dp_filter_t *filter)
{
    unsigned int offset;

    emit(filter, BPF_LD | BPF_H | BPF_IND, 4);
    require(filter, BPF_JGE | BPF_K, 4);
    emit(filter, BPF_ALU | BPF_ADD | BPF_K, 40);
    require_inner_size(filter);
    /* Extension headers (including fragments) take the ordinary path. */
    emit_ip_proto(filter, 6);
    emit(filter, BPF_MISC | BPF_TXA, 0);
    emit(filter, BPF_ALU | BPF_ADD | BPF_K, 40);
    emit(filter, BPF_ST, MEM_PORTS);
    for (offset = 8; offset < 40; offset += 4) {
        emit(filter, BPF_LD | BPF_W | BPF_IND, offset);
        mix(filter);
    }
}

static void fold_hash(glbx_dp_filter_t *filter, unsigned int bits)
{
    emit(filter, BPF_LDX | BPF_MEM, MEM_HASH);
    emit(filter, BPF_ALU | BPF_RSH | BPF_K, bits);
    emit(filter, BPF_ALU | BPF_XOR | BPF_X, 0);
}

/* MurmurHash3's 32-bit finalizer mixes port bits into the low bucket bits.
 * A single XOR-fold can send every flow in aligned port ranges to one queue. */
static void finalize_hash(glbx_dp_filter_t *filter)
{
    fold_hash(filter, 16);
    emit(filter, BPF_ALU | BPF_MUL | BPF_K, 0x85ebca6bU);
    emit(filter, BPF_ST, MEM_HASH);
    fold_hash(filter, 13);
    emit(filter, BPF_ALU | BPF_MUL | BPF_K, 0xc2b2ae35U);
    emit(filter, BPF_ST, MEM_HASH);
    fold_hash(filter, 16);
}

static void select_worker(glbx_dp_filter_t *filter, unsigned int worker_count)
{
    finalize_hash(filter);
    emit(filter, BPF_ALU | BPF_MOD | BPF_K, worker_count);
    emit(filter, BPF_ALU | BPF_ADD | BPF_K, 1);
    emit(filter, BPF_RET | BPF_A, 0);
}

/* Fold the bare TEID in MEM_HASH as mix() folds a word, so it reaches the
 * shared finalizer in the same form, and select its worker. */
static void select_teid_worker(glbx_dp_filter_t *filter,
        unsigned int worker_count)
{
    emit(filter, BPF_LD | BPF_MEM, MEM_HASH);
    emit(filter, BPF_ALU | BPF_MUL | BPF_K, HASH_MULTIPLIER);
    emit(filter, BPF_ST, MEM_HASH);
    select_worker(filter, worker_count);
}

static void build_filter(glbx_dp_filter_t *filter,
        glbx_dp_steering_e steering, unsigned int worker_count)
{
    unsigned int ipv4, skip_ipv4, i;

    emit_gtpu(filter);
    if (steering == GLBX_DP_STEER_BY_TEID) {
        /* A G-PDU that passed the GTP-U checks goes to its TEID's worker,
         * whatever the inner packet is. */
        select_teid_worker(filter, worker_count);
        return;
    }
    /* Every inner check precedes the first mix(), which unsteered()
     * asserts, so MEM_HASH still holds the bare TEID where one fails. */
    filter->checking_inner = true;
    emit(filter, BPF_STX, MEM_INNER);
    emit(filter, BPF_LD | BPF_B | BPF_IND, 0);
    emit(filter, BPF_ALU | BPF_RSH | BPF_K, 4);
    ipv4 = emit(filter, BPF_JMP | BPF_JEQ | BPF_K, 4);
    require(filter, BPF_JEQ | BPF_K, 6);
    emit_ipv6(filter);
    skip_ipv4 = emit(filter, BPF_JMP | BPF_JA, 0);
    patch_jump(filter, ipv4, filter->count, true);
    /* The IPv4 branch is entered before the IPv6 branch's mixes. */
    filter->mixed = false;
    emit_ipv4(filter);
    patch_ja(filter, skip_ipv4, filter->count);

    emit(filter, BPF_LDX | BPF_MEM, MEM_PORTS);
    emit(filter, BPF_LD | BPF_W | BPF_IND, 0);
    mix(filter);
    select_worker(filter, worker_count);

    if (!filter->teid_jump_count)
        return;
    for (i = 0; i < filter->teid_jump_count; i++)
        patch_ja(filter, filter->teid_jumps[i], filter->count);
    select_teid_worker(filter, worker_count);
}

static ogs_sock_t *open_member(ogs_sockaddr_t *addr, const char *device,
        const char *label)
{
    ogs_sock_t *sock;
    const int one = 1;

    sock = ogs_sock_socket(addr->ogs_sa_family, SOCK_DGRAM, IPPROTO_UDP);
    if (!sock)
        return NULL;
    if (setsockopt(sock->fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one)) < 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno,
                "Cannot enable SO_REUSEPORT on the %s socket", label);
        goto fail;
    }
    if ((device && ogs_bind_to_device(sock->fd, device) != OGS_OK) ||
            ogs_sock_bind(sock, addr) != OGS_OK ||
            ogs_nonblocking(sock->fd) != OGS_OK ||
            ogs_closeonexec(sock->fd) != OGS_OK)
        goto fail;
    return sock;

fail:
    ogs_sock_destroy(sock);
    return NULL;
}

/*
 * Every member sets SO_REUSEPORT, so the kernel would let another process of
 * the same user, such as a second native SGW-U or UPF on this address, join
 * the group silently and replace its steering program. A bind without
 * SO_REUSEPORT fails while any socket holds the address.
 */
static bool address_in_use(const ogs_sockaddr_t *addr, const char *device)
{
    int fd = socket(addr->ogs_sa_family, SOCK_DGRAM, IPPROTO_UDP);
    bool in_use;

    if (fd < 0)
        return false;
    if (device)
        ogs_bind_to_device(fd, device);
    in_use = bind(fd, &addr->sa, ogs_sockaddr_len(addr)) != 0 &&
        errno == EADDRINUSE;
    close(fd);
    return in_use;
}

int glbx_dp_socket_group_open(ogs_socknode_t *node, unsigned int worker_count,
        ogs_sock_t *worker_socks[], glbx_dp_steering_e steering,
        glbx_dp_unsteerable_e unsteerable, const char *label)
{
    glbx_dp_filter_t filter;
    struct sock_fprog program;
    ogs_sockaddr_t *addr;
    ogs_sock_t *control = NULL;
    const char *device;
    unsigned int i;
    char ip[OGS_ADDRSTRLEN];

    ogs_assert(node && node->addr && !node->sock && worker_socks);
    if (worker_count == 0 || worker_count > GLBX_DP_MAX_WORKERS) {
        ogs_error("%s socket group requires between 1 and %d workers",
                label, GLBX_DP_MAX_WORKERS);
        return OGS_ERROR;
    }
    memset(worker_socks, 0, worker_count * sizeof(*worker_socks));
    device = node->option ? node->option->so_bindtodevice : NULL;
    for (addr = node->addr; addr; addr = addr->next) {
        if (!OGS_PORT(addr)) {
            ogs_error("%s socket group requires a fixed UDP port", label);
            continue;
        }
        if (address_in_use(addr, device)) {
            ogs_error("%s address [%s]:%d is already in use", label,
                    OGS_ADDR(addr, ip), OGS_PORT(addr));
            continue;
        }
        control = open_member(addr, device, label);
        if (control)
            break;
    }
    if (!control)
        return OGS_ERROR;

    for (i = 0; i < worker_count; i++) {
        worker_socks[i] = open_member(addr, device, label);
        if (!worker_socks[i])
            goto fail;
    }
    memset(&filter, 0, sizeof(filter));
    filter.unsteerable_by_teid = unsteerable == GLBX_DP_UNSTEERABLE_BY_TEID;
    build_filter(&filter, steering, worker_count);
    program.len = filter.count;
    program.filter = filter.insn;
    if (setsockopt(control->fd, SOL_SOCKET, SO_ATTACH_REUSEPORT_CBPF,
                &program, sizeof(program)) < 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno,
                "Cannot attach the %s SO_REUSEPORT steering program", label);
        goto fail;
    }

    node->sock = control;
    ogs_info("%s socket group [%s]:%d, one control socket and %u workers, "
            "steering by %s", label, OGS_ADDR(addr, ip), OGS_PORT(addr),
            worker_count, steering == GLBX_DP_STEER_BY_TEID ?
                "TEID" : "TEID and inner flow");
    return OGS_OK;

fail:
    glbx_dp_socket_group_close(worker_socks, worker_count);
    ogs_sock_destroy(control);
    return OGS_ERROR;
}

bool glbx_dp_wait_transmitted(int fd, ogs_time_t deadline)
{
    for (;;) {
        int queued = 0;

        /* SIOCOUTQ is the socket's unreleased send memory. */
        if (ioctl(fd, SIOCOUTQ, &queued) < 0 || queued <= 0)
            return true;
        if (ogs_get_monotonic_time() >= deadline)
            return false;
        glbx_dp_idle();
    }
}

#else

bool glbx_dp_wait_transmitted(int fd, ogs_time_t deadline)
{
    return true;
}

int glbx_dp_socket_group_open(ogs_socknode_t *node, unsigned int worker_count,
        ogs_sock_t *worker_socks[], glbx_dp_steering_e steering,
        glbx_dp_unsteerable_e unsteerable, const char *label)
{
    ogs_error("%s socket groups require Linux SO_REUSEPORT steering", label);
    return OGS_ERROR;
}

#endif
