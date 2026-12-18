/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "../context.h"
#include "state.h"

static bool far_is_owned(const ogs_pfcp_sess_t *session,
        const ogs_pfcp_far_t *candidate)
{
    ogs_pfcp_far_t *far;

    ogs_list_for_each(&session->far_list, far) {
        if (far == candidate)
            return true;
    }
    return false;
}

static bool roaming(const ogs_pfcp_pdr_t *pdr, const ogs_pfcp_far_t *far)
{
    return (pdr->src_if_type_presence &&
            pdr->src_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING) ||
        (far->dst_if_type_presence &&
            far->dst_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING);
}

static bool has_extra_outer_headers(const ogs_pfcp_outer_header_creation_t *outer)
{
    return outer->ip4 || outer->ip6 || outer->udp4 || outer->udp6 ||
        outer->ctag || outer->stag || outer->n6 || outer->n19 ||
        outer->ssm_c_teid;
}

/*
 * An ordinary bearer relay: GTP-U in, the PDR the TEID hash resolves, a
 * forwarding FAR with plain GTP-U outer header creation, and nothing that
 * inspects or measures the packet. Indirect data forwarding, buffering,
 * End Marker requests and rules with QoS, usage or filters keep the
 * reference path. TS 29.244 clauses 5.2.1 and 8.2.56.
 */
static bool compile_tunnel(sgwu_dp_tunnel_t *entry, const sgwu_sess_t *sess,
        const ogs_pfcp_pdr_t *pdr, const ogs_sock_t *sock)
{
    const ogs_pfcp_far_t *far = pdr->far;
    const ogs_pfcp_outer_header_creation_t *outer;
    const ogs_gtp_node_t *node;

    if (pdr->sess != &sess->pfcp || !far || !far_is_owned(&sess->pfcp, far) ||
            roaming(pdr, far))
        return false;
    if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
            far->dst_if == OGS_PFCP_INTERFACE_CORE)
        entry->direction = SGWU_DP_UPLINK;
    else if (pdr->src_if == OGS_PFCP_INTERFACE_CORE &&
            far->dst_if == OGS_PFCP_INTERFACE_ACCESS)
        entry->direction = SGWU_DP_DOWNLINK;
    else
        return false;

    if (!pdr->f_teid_len || !pdr->f_teid.teid || pdr->f_teid.ch ||
            !(pdr->f_teid.ipv4 || pdr->f_teid.ipv6) ||
            pdr->outer_header_removal_len != 1 ||
            pdr->outer_header_removal.description !=
                OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP ||
            pdr->qfi || pdr->qer || pdr->num_of_urr || pdr->ue_ip_addr_len ||
            pdr->ipv4_framed_routes || pdr->ipv6_framed_routes ||
            pdr->sdf_filter_incomplete || ogs_list_first(&pdr->rule_list) ||
            ogs_pfcp_object_find_by_teid(pdr->f_teid.teid) != &pdr->obj)
        return false;

    if (far->apply_action != OGS_PFCP_APPLY_ACTION_FORW ||
            far->num_of_buffered_gtpu || far->smreq_flags.value)
        return false;

    /* The decoded OHC is authoritative. Workers send from the same socket
     * group that the reference path would use for this node. */
    outer = &far->outer_header_creation;
    node = far->gnode;
    if (!outer->teid || has_extra_outer_headers(outer) || !node ||
            node->sock != sock || sock->fd == INVALID_SOCKET)
        return false;
    switch (node->addr.ogs_sa_family) {
    case AF_INET:
        if (!outer->gtpu4 || node->addr.sin.sin_addr.s_addr !=
                (outer->gtpu6 ? outer->both.addr : outer->addr))
            return false;
        break;
    case AF_INET6:
        if (!outer->gtpu6 || memcmp(&node->addr.sin6.sin6_addr,
                outer->gtpu4 ? outer->both.addr6 : outer->addr6, OGS_IPV6_LEN))
            return false;
        break;
    default:
        return false;
    }

    entry->teid = pdr->f_teid.teid;
    entry->remote_teid = outer->teid;
    entry->peer.ss = node->addr.ss;
    return true;
}

static size_t teid_slot(uint32_t teid, size_t capacity)
{
    const uint8_t *bytes = (const uint8_t *)&teid;
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t i;

    for (i = 0; i < sizeof(teid); i++) {
        hash ^= bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return (size_t)(hash ^ (hash >> 32)) & (capacity - 1);
}

sgwu_dp_state_t *sgwu_dp_state_build(const ogs_sock_t *sock)
{
    sgwu_dp_state_t *state;
    sgwu_dp_tunnel_t *tunnels;
    sgwu_sess_t *sess;
    size_t capacity = 1, count = 0;

    state = calloc(1, sizeof(*state));
    if (!state)
        return NULL;

    ogs_list_for_each(&sgwu_self()->sess_list, sess)
        count += (size_t)ogs_list_count(&sess->pfcp.pdr_list);
    if (!count || !sock)
        return state;

    if (count > SIZE_MAX / sizeof(*tunnels) || count > SIZE_MAX / 4)
        goto fail;
    while (capacity < 2 * count)
        capacity *= 2;
    if (capacity > SIZE_MAX / sizeof(size_t))
        goto fail;

    tunnels = calloc(count, sizeof(*tunnels));
    state->tunnels = tunnels;
    state->teid_index = calloc(capacity, sizeof(*state->teid_index));
    if (!tunnels || !state->teid_index)
        goto fail;
    state->index_capacity = capacity;

    ogs_list_for_each(&sgwu_self()->sess_list, sess) {
        ogs_pfcp_pdr_t *pdr;

        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            sgwu_dp_tunnel_t *entry = &tunnels[state->count];
            size_t slot;

            memset(entry, 0, sizeof(*entry));
            if (!compile_tunnel(entry, sess, pdr, sock))
                continue;
            /* The TEID hash holds one PDR per TEID, so keys are unique. */
            slot = teid_slot(entry->teid, capacity);
            while (state->teid_index[slot])
                slot = (slot + 1) & (capacity - 1);
            state->teid_index[slot] = ++state->count;
        }
    }
    return state;

fail:
    sgwu_dp_state_free(state);
    return NULL;
}

void sgwu_dp_state_free(sgwu_dp_state_t *state)
{
    if (!state)
        return;
    free((void *)state->tunnels);
    free(state->teid_index);
    free(state);
}

const sgwu_dp_tunnel_t *sgwu_dp_lookup_teid(const sgwu_dp_state_t *state,
        uint32_t teid)
{
    size_t slot;

    if (!state || !state->teid_index)
        return NULL;
    slot = teid_slot(teid, state->index_capacity);
    while (state->teid_index[slot]) {
        const sgwu_dp_tunnel_t *tunnel = &state->tunnels[state->teid_index[slot] - 1];

        if (tunnel->teid == teid)
            return tunnel;
        slot = (slot + 1) & (state->index_capacity - 1);
    }
    return NULL;
}
