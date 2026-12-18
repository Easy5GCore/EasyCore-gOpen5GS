/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "../context.h"
#include "state.h"

static bool roaming(const ogs_pfcp_pdr_t *pdr, const ogs_pfcp_far_t *far)
{
    return (pdr->src_if_type_presence &&
            pdr->src_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING) ||
        (far->dst_if_type_presence &&
            far->dst_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING);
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
    const ogs_gtp_node_t *node;

    if (pdr->sess != &sess->pfcp || !far ||
            !glbx_dp_far_owned(&sess->pfcp, far) || roaming(pdr, far))
        return false;
    if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
            far->dst_if == OGS_PFCP_INTERFACE_CORE)
        entry->direction = SGWU_DP_UPLINK;
    else if (pdr->src_if == OGS_PFCP_INTERFACE_CORE &&
            far->dst_if == OGS_PFCP_INTERFACE_ACCESS)
        entry->direction = SGWU_DP_DOWNLINK;
    else
        return false;

    if (!glbx_dp_pdr_gtpu_in(pdr) || pdr->qfi || pdr->qer || pdr->num_of_urr || pdr->ue_ip_addr_len ||
            pdr->ipv4_framed_routes || pdr->ipv6_framed_routes ||
            pdr->sdf_filter_incomplete || ogs_list_first(&pdr->rule_list) ||
            ogs_pfcp_object_find_by_teid(pdr->f_teid.teid) != &pdr->obj)
        return false;

    if (far->apply_action != OGS_PFCP_APPLY_ACTION_FORW ||
            far->num_of_buffered_gtpu || far->smreq_flags.value)
        return false;

    /* Workers send from the socket group the reference path would use
     * for this node. */
    node = glbx_dp_far_gtpu_peer(far);
    if (!node || node->sock != sock)
        return false;

    entry->teid = pdr->f_teid.teid;
    entry->remote_teid = far->outer_header_creation.teid;
    entry->peer.ss = node->addr.ss;
    return true;
}

sgwu_dp_state_t *sgwu_dp_state_build(const ogs_sock_t *sock)
{
    sgwu_dp_state_t *state;
    sgwu_dp_tunnel_t *tunnels;
    sgwu_sess_t *sess;
    size_t count = 0;

    state = calloc(1, sizeof(*state));
    if (!state)
        return NULL;

    ogs_list_for_each(&sgwu_self()->sess_list, sess)
        count += (size_t)ogs_list_count(&sess->pfcp.pdr_list);
    if (!count || !sock)
        return state;

    if (count > SIZE_MAX / sizeof(*tunnels))
        goto fail;
    tunnels = calloc(count, sizeof(*tunnels));
    state->tunnels = tunnels;
    if (!tunnels || glbx_dp_index_init(&state->teid_index, count) != OGS_OK)
        goto fail;

    ogs_list_for_each(&sgwu_self()->sess_list, sess) {
        ogs_pfcp_pdr_t *pdr;

        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            sgwu_dp_tunnel_t *entry = &tunnels[state->count];

            memset(entry, 0, sizeof(*entry));
            if (!compile_tunnel(entry, sess, pdr, sock))
                continue;
            /* The TEID hash holds one PDR per TEID, so keys are unique. */
            glbx_dp_index_add(&state->teid_index, &entry->teid,
                    sizeof(entry->teid), state->count++);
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
    glbx_dp_index_free(&state->teid_index);
    free(state);
}

const sgwu_dp_tunnel_t *sgwu_dp_lookup_teid(const sgwu_dp_state_t *state,
        uint32_t teid)
{
    size_t entry, slot;

    if (!state)
        return NULL;
    for (entry = glbx_dp_index_first(&state->teid_index, &teid, sizeof(teid),
                &slot);
            entry != SIZE_MAX;
            entry = glbx_dp_index_next(&state->teid_index, &slot)) {
        if (state->tunnels[entry].teid == teid)
            return &state->tunnels[entry];
    }
    return NULL;
}
