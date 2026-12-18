/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef GLBX_DATAPLANE_SOCKET_GROUP_H
#define GLBX_DATAPLANE_SOCKET_GROUP_H

#include "pool.h"

/* One control socket plus worker_count receive sockets on the same GTP-U
 * endpoint. A classic BPF reuseport program hashes the TEID and the inner
 * IPv4 or IPv6 TCP/UDP tuple, so each flow stays on one worker socket while
 * the group is unchanged. Path management, fragments, other protocols and
 * malformed packets reach the control socket. The caller owns worker_socks
 * and removes their poll registrations or joins their workers before closing
 * them. The caller's node owns node->sock. The label names the group in
 * logs, such as "UPF N3". */
int glbx_dp_socket_group_open(ogs_socknode_t *node, unsigned int worker_count,
        ogs_sock_t *worker_socks[], const char *label);
void glbx_dp_socket_group_close(ogs_sock_t *worker_socks[],
        unsigned int worker_count);

#endif
