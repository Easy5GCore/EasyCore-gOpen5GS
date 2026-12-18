/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "../context.h"
#include "state.h"

enum dp_key {
    DP_TEID,
    DP_IPV4,
    DP_IPV6,
};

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

static bool copy_usage(upf_dp_session_t *entry, int direction,
        const ogs_pfcp_pdr_t *pdr)
{
    static const ogs_pfcp_reporting_triggers_t admitted = {
        .volume_threshold = 1, .volume_quota = 1,
    };
    int i;

    if (pdr->num_of_urr < 0 || pdr->num_of_urr > OGS_MAX_NUM_OF_URR)
        return false;
    for (i = 0; i < pdr->num_of_urr; i++) {
        ogs_pfcp_urr_t *urr;

        ogs_list_for_each(&pdr->sess->urr_list, urr) {
            if (urr == pdr->urr[i])
                break;
        }
        if (!urr || urr->id == 0 || urr->id > OGS_MAX_NUM_OF_URR)
            return false;
        if ((urr->rep_triggers.reptri_5 & ~admitted.reptri_5) ||
                (urr->rep_triggers.reptri_6 & ~admitted.reptri_6) ||
                urr->rep_triggers.reptri_7)
            return false;
        entry->urr_ids[direction][i] = urr->id;
    }
    entry->urr_count[direction] = pdr->num_of_urr;
    return true;
}

static bool copy_addresses(upf_dp_session_t *entry, const upf_sess_t *sess,
        const ogs_pfcp_ue_ip_addr_t *requested)
{
    const ogs_pfcp_subnet_t *subnet;

    if (!!sess->ipv4 != requested->ipv4 || !!sess->ipv6 != requested->ipv6 ||
            requested->chv4 || requested->chv6 || requested->ipv6d ||
            requested->ip6pl)
        return false;
    if (sess->ipv4) {
        uint32_t address = requested->ipv6 ? requested->both.addr : requested->addr;

        subnet = sess->ipv4->subnet;
        if ((address && address != sess->ipv4->addr[0]) ||
                !subnet || subnet->family != AF_INET || !subnet->dev ||
                subnet->dev->is_tap || subnet->dev->fd == INVALID_SOCKET ||
                (subnet->dnn[0] && strcmp(subnet->dnn, sess->apn_dnn)) ||
                ogs_hash_get(upf_self()->ipv4_hash, sess->ipv4->addr,
                    OGS_IPV4_LEN) != sess)
            return false;
        entry->dev4 = subnet->dev;
        memcpy(entry->ipv4, sess->ipv4->addr, sizeof(entry->ipv4));
        memcpy(entry->subnet4, subnet->sub.sub, sizeof(entry->subnet4));
        memcpy(entry->mask4, subnet->sub.mask, sizeof(entry->mask4));
    }
    if (sess->ipv6) {
        const uint8_t *address = requested->ipv4 ? requested->both.addr6 :
            requested->addr6;
        const uint8_t unspecified[OGS_IPV6_LEN] = {0};

        subnet = sess->ipv6->subnet;
        if ((memcmp(address, unspecified, OGS_IPV6_DEFAULT_PREFIX_LEN / 8) &&
                    memcmp(address, sess->ipv6->addr,
                        OGS_IPV6_DEFAULT_PREFIX_LEN / 8)) ||
                !subnet || subnet->family != AF_INET6 || !subnet->dev ||
                subnet->dev->is_tap || subnet->dev->fd == INVALID_SOCKET ||
                (subnet->dnn[0] && strcmp(subnet->dnn, sess->apn_dnn)) ||
                ogs_hash_get(upf_self()->ipv6_hash, sess->ipv6->addr,
                    OGS_IPV6_DEFAULT_PREFIX_LEN / 8) != sess)
            return false;
        entry->dev6 = subnet->dev;
        memcpy(entry->ipv6, sess->ipv6->addr, sizeof(entry->ipv6));
        memcpy(entry->subnet6, subnet->sub.sub, sizeof(entry->subnet6));
        memcpy(entry->mask6, subnet->sub.mask, sizeof(entry->mask6));
    }
    return entry->dev4 || entry->dev6;
}

/* An EPC uplink PDR also names the UE address, as its source (TS 29.244
 * clause 8.2.62). After allocation the reference path ignores it, and a
 * worker checks every inner source address against the same lease. */
static bool uplink_source_matches(const upf_sess_t *sess,
        const ogs_pfcp_ue_ip_addr_t *source)
{
    const uint8_t unspecified[OGS_IPV6_LEN] = {0};

    if (source->sd != OGS_PFCP_UE_IP_SRC ||
            !!sess->ipv4 != source->ipv4 || !!sess->ipv6 != source->ipv6 ||
            source->chv4 || source->chv6 || source->ipv6d || source->ip6pl)
        return false;
    if (sess->ipv4) {
        uint32_t address = source->ipv6 ? source->both.addr : source->addr;

        if (address && address != sess->ipv4->addr[0])
            return false;
    }
    if (sess->ipv6) {
        const uint8_t *address = source->ipv4 ? source->both.addr6 :
            source->addr6;

        if (memcmp(address, unspecified, OGS_IPV6_DEFAULT_PREFIX_LEN / 8) &&
                memcmp(address, sess->ipv6->addr,
                    OGS_IPV6_DEFAULT_PREFIX_LEN / 8))
            return false;
    }
    return true;
}

static bool incoming_tunnel(const ogs_pfcp_pdr_t *pdr)
{
    return pdr->f_teid_len && pdr->f_teid.teid && !pdr->f_teid.ch &&
        (pdr->f_teid.ipv4 || pdr->f_teid.ipv6) &&
        pdr->outer_header_removal_len == 1 &&
        pdr->outer_header_removal.description ==
            OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
}

static bool has_extra_outer_headers(const ogs_pfcp_outer_header_creation_t *outer)
{
    return outer->ip4 || outer->ip6 || outer->udp4 || outer->udp6 ||
        outer->ctag || outer->stag || outer->n6 || outer->n19 ||
        outer->ssm_c_teid;
}

static bool plain_n6(const ogs_pfcp_far_t *far)
{
    const ogs_pfcp_outer_header_creation_t *outer = &far->outer_header_creation;

    return !outer->gtpu4 && !outer->gtpu6 && !outer->teid &&
        !has_extra_outer_headers(outer);
}

static bool copy_downlink_tunnel(upf_dp_session_t *entry,
        const ogs_pfcp_far_t *far)
{
    const ogs_pfcp_outer_header_creation_t *outer = &far->outer_header_creation;
    const ogs_gtp_node_t *node = far->gnode;

    /* The decoded OHC is authoritative. The cached length is used by SMF
     * serializers and remains zero on the UPF's PFCP receive path. */
    if (!outer->teid || has_extra_outer_headers(outer) || !node || !node->sock ||
            node->sock->fd == INVALID_SOCKET)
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
    entry->n3 = node->sock;
    entry->peer.ss = node->addr.ss;
    entry->downlink_teid = outer->teid;
    return true;
}

static bool copy_qos(upf_dp_session_t *entry, const ogs_pfcp_pdr_t *ul,
        const ogs_pfcp_pdr_t *dl)
{
    ogs_pfcp_qer_t *qer;

    /* A common non-GBR flow uses one QER for both directions. An EPC bearer
     * has no QFI, and its QER carries the APN-AMBR only when one is set.
     * Without a QFI both paths use the plain G-PDU header, as the reference
     * does when the QER has no QFI. */
    if (ul->qer != dl->qer || dl->qfi || ul->qfi > 63)
        return false;
    if (!ul->qer)
        return !ul->qfi;
    ogs_list_for_each(&ul->sess->qer_list, qer) {
        if (qer != ul->qer)
            continue;
        if (qer->qfi != ul->qfi ||
                qer->gate_status.uplink != OGS_PFCP_GATE_OPEN ||
                qer->gate_status.downlink != OGS_PFCP_GATE_OPEN ||
                qer->gbr.uplink || qer->gbr.downlink)
            return false;
        entry->uplink_qfi = ul->qfi;
        entry->downlink_qfi = qer->qfi;
        entry->uplink_bps = qer->mbr.uplink;
        entry->downlink_bps = qer->mbr.downlink;
        return true;
    }
    return false;
}

static bool disjoint_control_rules(const ogs_pfcp_pdr_t *ul,
        const ogs_pfcp_pdr_t *cp2up, const ogs_pfcp_pdr_t *up2cp)
{
    ogs_pfcp_rule_t *rule;

    /* CP-to-UP can never select packets received on the ordinary UL TEID. */
    if (cp2up && (!incoming_tunnel(cp2up) ||
            cp2up->f_teid.teid == ul->f_teid.teid))
        return false;
    if (!up2cp)
        return true;

    /* UP-to-CP may share the ordinary TEID for IPv6 Router Solicitation.
     * Forwarding workers accept direct TCP/UDP only, so these rules cannot
     * match a worker-eligible packet even when the control rule wins precedence. */
    if (up2cp->sdf_filter_incomplete || !ogs_list_first(&up2cp->rule_list))
        return false;
    ogs_list_for_each(&up2cp->rule_list, rule) {
        if (rule->ipfw.proto != IPPROTO_ICMPV6)
            return false;
    }
    return true;
}

static bool compile_session(upf_dp_session_t *entry, const upf_sess_t *sess)
{
    ogs_pfcp_pdr_t *pdr;
    const ogs_pfcp_pdr_t *ul = NULL, *dl = NULL;
    const ogs_pfcp_pdr_t *cp2up = NULL, *up2cp = NULL;
    const char *dnn = sess->apn_dnn;

    if (!dnn || !dnn[0] || !sess->upf_n4_seid ||
            sess->ipv4_framed_routes || sess->ipv6_framed_routes)
        return false;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        const ogs_pfcp_far_t *far = pdr->far;

        if (pdr->sess != &sess->pfcp || !far_is_owned(&sess->pfcp, far) ||
                (pdr->dnn && strcmp(dnn, pdr->dnn)) ||
                (far->dnn && strcmp(dnn, far->dnn)))
            return false;
        if (pdr->src_if == OGS_PFCP_INTERFACE_CP_FUNCTION && !cp2up) {
            cp2up = pdr;
        } else if (pdr->src_if == OGS_PFCP_INTERFACE_CORE &&
                pdr->src_if_type_presence &&
                pdr->src_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N6 && !dl) {
            dl = pdr;
        } else if (pdr->src_if == OGS_PFCP_INTERFACE_ACCESS &&
                pdr->src_if_type_presence &&
                pdr->src_if_type == OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS) {
            if (far->dst_if == OGS_PFCP_INTERFACE_CORE && !ul)
                ul = pdr;
            else if (far->dst_if == OGS_PFCP_INTERFACE_CP_FUNCTION && !up2cp)
                up2cp = pdr;
            else
                return false;
        } else {
            return false;
        }
    }

    if (!ul || !dl || !ul->dnn || !dl->dnn || !ul->far->dnn || !dl->far->dnn ||
            !incoming_tunnel(ul) || dl->f_teid_len ||
            (ul->ue_ip_addr_len &&
                !uplink_source_matches(sess, &ul->ue_ip_addr)) ||
            !dl->ue_ip_addr_len || dl->ue_ip_addr.sd != OGS_PFCP_UE_IP_DST ||
            ul->sdf_filter_incomplete || dl->sdf_filter_incomplete ||
            ogs_list_first(&ul->rule_list) || ogs_list_first(&dl->rule_list) ||
            ul->far->apply_action != OGS_PFCP_APPLY_ACTION_FORW ||
            dl->far->apply_action != OGS_PFCP_APPLY_ACTION_FORW ||
            !ul->far->dst_if_type_presence ||
            ul->far->dst_if_type != OGS_PFCP_3GPP_INTERFACE_TYPE_N6 ||
            !plain_n6(ul->far) ||
            dl->far->dst_if != OGS_PFCP_INTERFACE_ACCESS ||
            !dl->far->dst_if_type_presence ||
            dl->far->dst_if_type != OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS ||
            ul->far->num_of_buffered_gtpu || dl->far->num_of_buffered_gtpu ||
            ul->far->smreq_flags.value || dl->far->smreq_flags.value ||
            ogs_pfcp_object_find_by_teid(ul->f_teid.teid) != &sess->pfcp.obj ||
            !disjoint_control_rules(ul, cp2up, up2cp))
        return false;

    entry->seid = sess->upf_n4_seid;
    entry->uplink_teid = ul->f_teid.teid;
    return copy_addresses(entry, sess, &dl->ue_ip_addr) &&
        copy_downlink_tunnel(entry, dl->far) &&
        copy_qos(entry, ul, dl) && copy_usage(entry, UPF_DP_UPLINK, ul) &&
        copy_usage(entry, UPF_DP_DOWNLINK, dl);
}

static const void *session_key(const upf_dp_session_t *session, enum dp_key key)
{
    switch (key) {
    case DP_TEID: return &session->uplink_teid;
    case DP_IPV4: return session->ipv4;
    case DP_IPV6: return session->ipv6;
    }
    ogs_assert_if_reached();
    return NULL;
}

static size_t key_slot(const void *key, size_t size, size_t capacity)
{
    const uint8_t *bytes = key;
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t i;

    for (i = 0; i < size; i++) {
        hash ^= bytes[i];
        hash *= UINT64_C(1099511628211);
    }
    return (size_t)(hash ^ (hash >> 32)) & (capacity - 1);
}

static void index_session(const upf_dp_state_t *state, size_t *index,
        size_t session_index, enum dp_key key, size_t key_size)
{
    size_t slot = key_slot(session_key(&state->sessions[session_index], key),
            key_size, state->index_capacity);

    while (index[slot])
        slot = (slot + 1) & (state->index_capacity - 1);
    index[slot] = session_index + 1;
}

static const upf_dp_session_t *lookup(const upf_dp_state_t *state,
        const size_t *index, enum dp_key kind, const void *key, size_t size)
{
    size_t slot;

    if (!index)
        return NULL;
    slot = key_slot(key, size, state->index_capacity);
    while (index[slot]) {
        const upf_dp_session_t *session = &state->sessions[index[slot] - 1];

        if (!memcmp(session_key(session, kind), key, size))
            return session;
        slot = (slot + 1) & (state->index_capacity - 1);
    }
    return NULL;
}

upf_dp_state_t *upf_dp_state_build(void)
{
    upf_dp_state_t *state;
    upf_dp_session_t *sessions;
    upf_sess_t *sess;
    size_t capacity = 1, count = (size_t)ogs_list_count(&upf_self()->sess_list);

    state = calloc(1, sizeof(*state));
    if (!state)
        return NULL;
    if (!count)
        return state;

    if (count > SIZE_MAX / sizeof(*sessions) || count > SIZE_MAX / 4)
        goto fail;
    while (capacity < 2 * count)
        capacity *= 2;
    if (capacity > SIZE_MAX / sizeof(size_t))
        goto fail;

    sessions = calloc(count, sizeof(*sessions));
    state->sessions = sessions;
    state->teid_index = calloc(capacity, sizeof(*state->teid_index));
    state->ipv4_index = calloc(capacity, sizeof(*state->ipv4_index));
    state->ipv6_index = calloc(capacity, sizeof(*state->ipv6_index));
    if (!sessions || !state->teid_index || !state->ipv4_index ||
            !state->ipv6_index)
        goto fail;
    state->index_capacity = capacity;

    ogs_list_for_each(&upf_self()->sess_list, sess) {
        upf_dp_session_t *entry = &sessions[state->count];

        memset(entry, 0, sizeof(*entry));
        if (!compile_session(entry, sess))
            continue;
        index_session(state, state->teid_index, state->count,
                DP_TEID, sizeof(entry->uplink_teid));
        if (entry->dev4)
            index_session(state, state->ipv4_index, state->count,
                    DP_IPV4, sizeof(entry->ipv4));
        if (entry->dev6)
            index_session(state, state->ipv6_index, state->count,
                    DP_IPV6, OGS_IPV6_DEFAULT_PREFIX_LEN / 8);
        state->count++;
    }
    return state;

fail:
    upf_dp_state_free(state);
    return NULL;
}

void upf_dp_state_free(upf_dp_state_t *state)
{
    if (!state)
        return;
    free((void *)state->sessions);
    free(state->teid_index);
    free(state->ipv4_index);
    free(state->ipv6_index);
    free(state);
}

const upf_dp_session_t *upf_dp_lookup_teid(const upf_dp_state_t *state,
        uint32_t teid)
{
    if (!state)
        return NULL;
    return lookup(state, state->teid_index, DP_TEID, &teid, sizeof(teid));
}

const upf_dp_session_t *upf_dp_lookup_ip(const upf_dp_state_t *state,
        int family, const uint8_t *address)
{
    if (!state || !address)
        return NULL;
    if (family == AF_INET)
        return lookup(state, state->ipv4_index, DP_IPV4, address, OGS_IPV4_LEN);
    if (family == AF_INET6)
        return lookup(state, state->ipv6_index, DP_IPV6, address,
                OGS_IPV6_DEFAULT_PREFIX_LEN / 8);
    return NULL;
}
