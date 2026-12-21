/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(GLBX_DP_INSIDE) && !defined(GLBX_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef GLBX_DATAPLANE_SOCKET_GROUP_H
#define GLBX_DATAPLANE_SOCKET_GROUP_H

#include "ogs-core.h"
#include "dataplane-limits.h"

#ifdef __cplusplus
extern "C" {
#endif

/* How the steering program selects a worker for a G-PDU. */
typedef enum {
    /* The TEID and the inner IPv4 or IPv6 TCP/UDP tuple. The flows of one
     * tunnel spread across workers and each flow stays on one, so packets
     * of different flows of a tunnel can leave in another order than they
     * arrived in. For the UPF's N3. */
    GLBX_DP_STEER_BY_FLOW = 0,
    /* The TEID alone. The program never reads the inner packet, so every
     * G-PDU of a tunnel, whatever it carries, reaches one worker and leaves
     * in arrival order, as on the single-threaded path. Different tunnels
     * still spread across workers. For the SGW-U relay: some eNBs deliver
     * far less when one bearer's packets arrive interleaved from several
     * CPUs. */
    GLBX_DP_STEER_BY_TEID,
} glbx_dp_steering_e;

/* With GLBX_DP_STEER_BY_FLOW, where a G-PDU goes when the steering program
 * cannot read an inner flow: the inner packet is not an unfragmented IPv4
 * or IPv6 TCP/UDP datagram that fits the GTP-U length. */
typedef enum {
    /* The control socket, for a receiver that inspects the inner packet. */
    GLBX_DP_UNSTEERABLE_TO_CONTROL = 0,
    /* The worker the TEID alone selects, for a relay that does not. */
    GLBX_DP_UNSTEERABLE_BY_TEID,
} glbx_dp_unsteerable_e;

/* One control socket plus worker_count receive sockets on the same GTP-U
 * endpoint. A classic BPF reuseport program checks the GTP-U header and
 * hashes the TEID, with GLBX_DP_STEER_BY_FLOW also the inner IPv4 or IPv6
 * TCP/UDP tuple, so each tunnel or each flow stays on one worker socket
 * while the group is unchanged. Path management, G-PDUs with TEID 0 and
 * truncated or malformed GTP-U headers reach the control socket. With
 * GLBX_DP_STEER_BY_FLOW, unsteerable selects where fragments, other
 * protocols and malformed inner packets go; GLBX_DP_STEER_BY_TEID ignores
 * it. Fails if any socket already holds the address. The caller owns
 * worker_socks and removes their poll registrations or joins their workers
 * before closing them. The caller's node owns node->sock. The label names
 * the group in logs, such as "UPF N3". */
int glbx_dp_socket_group_open(ogs_socknode_t *node, unsigned int worker_count,
        ogs_sock_t *worker_socks[], glbx_dp_steering_e steering,
        glbx_dp_unsteerable_e unsteerable, const char *label);
void glbx_dp_socket_group_close(ogs_sock_t *worker_socks[],
        unsigned int worker_count);

/*
 * Wait until the kernel has released every datagram sent on fd, or until
 * the monotonic deadline. sendmmsg() returns while packets still wait in a
 * NIC transmit queue, and with transmit queues chosen per CPU (XPS) a packet
 * sent later from another CPU can leave first. Returns false on timeout.
 */
bool glbx_dp_wait_transmitted(int fd, ogs_time_t deadline);

struct mmsghdr;

/*
 * Transmit counters for one worker socket. glbx_dp_send_batch() adds to
 * them; the caller publishes them to readers on other threads.
 */
typedef struct glbx_dp_tx_stats_s {
    uint64_t calls;         /* sendmmsg() system calls */
    uint64_t attempts;      /* datagrams offered for sending */
    uint64_t sent;          /* datagrams the kernel accepted */
    uint64_t eagain;        /* calls refused because the socket buffer was full */
    uint64_t eintr;         /* calls or waits a signal interrupted */
    uint64_t waits;         /* waits for socket buffer space */
    uint64_t wait_timeouts; /* waits that ended without space */
    uint64_t errors;        /* datagrams the kernel refused on their own */
    uint64_t dropped;       /* datagrams not sent, errors included */
} glbx_dp_tx_stats_t;

/* The transmit side of one worker socket, used by its worker alone. */
typedef struct glbx_dp_tx_s {
    int fd;
    unsigned int batch;     /* most datagrams per system call */
    /* The longest time one glbx_dp_send_batch() call waits for socket
     * buffer space, in microseconds. 0 never waits. */
    unsigned int wait_usec;
    /* A wait ran out and no datagram has been sent since: the next full
     * buffer drops at once instead of waiting again. */
    bool congested;
} glbx_dp_tx_t;

/*
 * Send count prepared datagrams on a worker socket in order, at most
 * tx->batch per system call. A full socket buffer (EAGAIN) is transient
 * backpressure from the transmit queue below the socket: the call waits
 * until the kernel reports buffer space and sends the rest, in the same
 * order, for at most tx->wait_usec in total. Whatever is still unsent then
 * is dropped, and the socket counts as congested until a datagram leaves,
 * so a stuck interface costs one wait rather than one per call. The caller
 * keeps no queue: while it waits, new packets stay in its receive socket's
 * bounded buffer. A datagram the kernel refuses on its own is skipped.
 * Afterwards msg_len is the bytes sent, or 0 for a datagram that was not.
 * Adds to *stats and returns the number sent.
 */
unsigned int glbx_dp_send_batch(glbx_dp_tx_t *tx, struct mmsghdr *messages,
        unsigned int count, glbx_dp_tx_stats_t *stats);

#ifdef __cplusplus
}
#endif

#endif
