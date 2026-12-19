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
 * Send count prepared datagrams on a worker socket without blocking, at
 * most batch per system call, counting the calls in *calls. Under a full
 * socket buffer the rest are dropped; a datagram the kernel refuses alone
 * is skipped. Afterwards msg_len is the bytes sent, or 0 for a datagram
 * that was not. Returns the number sent.
 */
unsigned int glbx_dp_send_batch(int fd, struct mmsghdr *messages,
        unsigned int count, unsigned int batch, uint64_t *calls);

#ifdef __cplusplus
}
#endif

#endif
