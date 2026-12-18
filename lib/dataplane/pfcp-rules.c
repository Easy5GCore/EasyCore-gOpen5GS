/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "pfcp-rules.h"

bool glbx_dp_far_owned(const ogs_pfcp_sess_t *session,
        const ogs_pfcp_far_t *candidate)
{
    ogs_pfcp_far_t *far;

    ogs_list_for_each(&session->far_list, far) {
        if (far == candidate)
            return true;
    }
    return false;
}

bool glbx_dp_pdr_gtpu_in(const ogs_pfcp_pdr_t *pdr)
{
    return pdr->f_teid_len && pdr->f_teid.teid && !pdr->f_teid.ch &&
        (pdr->f_teid.ipv4 || pdr->f_teid.ipv6) &&
        pdr->outer_header_removal_len == 1 &&
        pdr->outer_header_removal.description ==
            OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
}

bool glbx_dp_extra_outer_headers(const ogs_pfcp_outer_header_creation_t *outer)
{
    return outer->ip4 || outer->ip6 || outer->udp4 || outer->udp6 ||
        outer->ctag || outer->stag || outer->n6 || outer->n19 ||
        outer->ssm_c_teid;
}

const ogs_gtp_node_t *glbx_dp_far_gtpu_peer(const ogs_pfcp_far_t *far)
{
    const ogs_pfcp_outer_header_creation_t *outer = &far->outer_header_creation;
    const ogs_gtp_node_t *node = far->gnode;

    /* The decoded OHC is authoritative. Its cached length is used by SMF
     * serializers and stays zero on the UP function's PFCP receive path. */
    if (!outer->teid || glbx_dp_extra_outer_headers(outer) || !node ||
            !node->sock || node->sock->fd == INVALID_SOCKET)
        return NULL;
    switch (node->addr.ogs_sa_family) {
    case AF_INET:
        if (!outer->gtpu4 || node->addr.sin.sin_addr.s_addr !=
                (outer->gtpu6 ? outer->both.addr : outer->addr))
            return NULL;
        return node;
    case AF_INET6:
        if (!outer->gtpu6 || memcmp(&node->addr.sin6.sin6_addr,
                outer->gtpu4 ? outer->both.addr6 : outer->addr6, OGS_IPV6_LEN))
            return NULL;
        return node;
    default:
        return NULL;
    }
}
