/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * S2b (ePDG) peers served at the same time by two or more ePDG nodes, each
 * with its own GTP-C address and Restart Counter. A phone whose ePDG node
 * is lost, or which is moved, attaches again through another node, often
 * with the same UE address, while its old PDN connection still exists here,
 * in the UPF, the PCRF and the AAA.
 *
 * replace_cross_peer
 *   TS 29.274 7.2.1 treats a colliding Create Session Request as a new
 *   session. The stock SMF removed the old context at once, without a PFCP
 *   Session Deletion, a Gx CCR-T or an S6b STR (the UPF, PCRF and AAA
 *   sessions leaked). When the old session belongs to another S2b peer (or
 *   to an earlier incarnation of the same peer), it is now kept until the
 *   new session's Gx CCR-I has succeeded and then released locally: PFCP
 *   deletion, then Gx CCR-T and S6b STR, nothing on S2b. The PCRF so sees
 *   the CCR-I for the UE address before the old CCR-T and keeps the Rx
 *   (P-CSCF) sessions of that address (src/pcrf, address_moved()).
 *
 * peer_restart_cleanup
 *   TS 23.007 17.1A.1: a PGW that sees a new Restart Counter from an ePDG
 *   deletes the PDN connections of that ePDG. Only the sessions created
 *   before the change are released, locally.
 *
 * path_failure_hold, echo_interval
 *   TS 23.007 20.1/20.2.1: Echo Requests to every S2b peer with sessions;
 *   after N3 unanswered tries the path is down, and if nothing is heard from
 *   the peer during the maximum path failure duration, its sessions are
 *   released locally.
 *
 * Only S2b sessions (EPC, GTPv2, RAT type WLAN: the SMF serves WLAN access
 * only over S2b) and S2b peers (GTP-C nodes that created such sessions) are
 * concerned. The UE address of a released session that another session now
 * holds is handed to that session instead of being freed.
 */

#include "s2b-peer.h"

bool smf_sess_is_s2b(smf_sess_t *sess)
{
    return sess && sess->epc && sess->gtp.version == 2 &&
        sess->gtp_rat_type == OGS_GTP2_RAT_TYPE_WLAN;
}

bool smf_s2b_enabled(void)
{
    return smf_self()->s2b.replace_cross_peer ||
        smf_self()->s2b.peer_restart_cleanup ||
        smf_self()->s2b.path_failure_hold > 0;
}

static int parse_seconds(const char *key, const char *v,
        long min, ogs_time_t *out)
{
    char *end = NULL;
    long n;

    if (!v || !*v) {
        ogs_error("smf.s2b.%s: no value", key);
        return OGS_ERROR;
    }
    errno = 0;
    n = strtol(v, &end, 10);
    if (errno || !end || *end || n < min || n > 86400) {
        ogs_error("smf.s2b.%s: [%s] is not a number of seconds "
                "(%ld to 86400)", key, v, min);
        return OGS_ERROR;
    }
    *out = ogs_time_from_sec(n);
    return OGS_OK;
}

int smf_s2b_parse_config(ogs_yaml_iter_t *s2b_iter)
{
    ogs_assert(s2b_iter);

    while (ogs_yaml_iter_next(s2b_iter)) {
        const char *s2b_key = ogs_yaml_iter_key(s2b_iter);
        ogs_assert(s2b_key);
        if (!strcmp(s2b_key, "replace_cross_peer")) {
            smf_self()->s2b.replace_cross_peer =
                ogs_yaml_iter_bool(s2b_iter);
        } else if (!strcmp(s2b_key, "peer_restart_cleanup")) {
            smf_self()->s2b.peer_restart_cleanup =
                ogs_yaml_iter_bool(s2b_iter);
        } else if (!strcmp(s2b_key, "path_failure_hold")) {
            if (parse_seconds(s2b_key, ogs_yaml_iter_value(s2b_iter), 0,
                        &smf_self()->s2b.path_failure_hold) != OGS_OK)
                return OGS_ERROR;
        } else if (!strcmp(s2b_key, "echo_interval")) {
            if (parse_seconds(s2b_key, ogs_yaml_iter_value(s2b_iter), 1,
                        &smf_self()->s2b.echo_interval) != OGS_OK)
                return OGS_ERROR;
        } else
            ogs_warn("unknown key `%s`", s2b_key);
    }

    return OGS_OK;
}

int smf_s2b_validate_config(void)
{
    if (smf_self()->s2b.path_failure_hold &&
        smf_self()->s2b.echo_interval < ogs_time_from_sec(60))
        ogs_warn("smf.s2b.echo_interval [%lld s] is shorter than 60 s: "
                "TS 23.007 clause 20.1 sends an Echo Request at most every "
                "60 s on each path",
                (long long)ogs_time_to_sec(smf_self()->s2b.echo_interval));

    if (smf_self()->s2b.peer_restart_cleanup &&
        !ogs_gtp_restart_counter_enabled())
        ogs_warn("smf.s2b.peer_restart_cleanup has no effect: with "
                "smf.gtpc.restart_counter false, peer restarts are not "
                "detected");

    if (smf_s2b_enabled())
        ogs_info("S2b peers: replace_cross_peer [%s] "
                "peer_restart_cleanup [%s] path_failure_hold [%lld s] "
                "echo_interval [%lld s]",
                smf_self()->s2b.replace_cross_peer ? "true" : "false",
                smf_self()->s2b.peer_restart_cleanup ? "true" : "false",
                (long long)ogs_time_to_sec(
                    smf_self()->s2b.path_failure_hold),
                (long long)ogs_time_to_sec(smf_self()->s2b.echo_interval));

    return OGS_OK;
}

static const char *peer_addr(ogs_gtp_node_t *gnode, char *buf)
{
    return gnode ? OGS_ADDR(&gnode->addr, buf) : "unknown";
}

/* Already on its way out: it finishes on its own. */
static bool sess_releasing(smf_sess_t *sess)
{
    return OGS_FSM_CHECK(&sess->sm, smf_gsm_state_wait_pfcp_deletion) ||
        OGS_FSM_CHECK(&sess->sm, smf_gsm_state_wait_epc_auth_release) ||
        OGS_FSM_CHECK(&sess->sm, smf_gsm_state_session_will_release) ||
        OGS_FSM_CHECK(&sess->sm, smf_gsm_state_exception);
}

/* Created by another S2b peer, or by an earlier incarnation of gnode. */
static bool peer_changed(smf_sess_t *sess, ogs_gtp_node_t *gnode)
{
    if (sess->gnode != gnode)
        return true;

    return sess->s2b.peer_recovery_known && gnode->recovery_known &&
        sess->s2b.peer_recovery != gnode->recovery_value;
}

/* gnode's Restart Counter has just changed: was sess created before? */
static bool from_old_incarnation(smf_sess_t *sess, ogs_gtp_node_t *gnode)
{
    return !sess->s2b.peer_recovery_known ||
        sess->s2b.peer_recovery != gnode->recovery_value;
}

/* The new session that will release sess after its Gx CCR-I, if any. */
static smf_sess_t *pending_replacer(smf_sess_t *sess)
{
    smf_sess_t *new_sess = NULL;

    if (sess->s2b.replaced_by_id == OGS_INVALID_POOL_ID)
        return NULL;

    new_sess = smf_sess_find_by_id(sess->s2b.replaced_by_id);
    if (new_sess && new_sess->s2b.replaces_id == sess->id &&
        OGS_FSM_CHECK(&new_sess->sm, smf_gsm_state_wait_epc_auth_initial))
        return new_sess;

    return NULL;
}

/*
 * Local release: the session FSM moves to wait_pfcp_deletion, whose entry
 * sends the PFCP Session Deletion Request; the answer starts the Gx/Gy
 * CCR-T and the S6b STR. With no GTP transaction, nothing is sent to the
 * GTP-C peer. Dispatched at once so that the session cannot be picked by a
 * collision or a cleanup in between.
 */
static bool release_local(smf_sess_t *sess)
{
    smf_event_t e;

    ogs_assert(sess);

    if (!OGS_FSM_CHECK(&sess->sm, smf_gsm_state_operational) ||
        !sess->pfcp_node)
        return false;

    memset(&e, 0, sizeof(e));
    e.h.id = SMF_EVT_SESSION_RELEASE;
    e.sess_id = sess->id;
    e.h.sbi.state = OGS_PFCP_DELETE_TRIGGER_LOCAL_INITIATED;
    ogs_fsm_dispatch(&sess->sm, &e);

    return true;
}

smf_sess_t *smf_s2b_resolve_collision(
        smf_ue_t *smf_ue, const char *apn, ogs_gtp_node_t *gnode)
{
    smf_sess_t *sess = NULL, *replace = NULL;
    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    ogs_assert(smf_ue);
    ogs_assert(apn);
    ogs_assert(gnode);

    /* Newest first: removing a newer session that was about to replace an
     * older one makes the older one a candidate again. */
again:
    ogs_list_reverse_for_each(&smf_ue->sess_list, sess) {
        if (sess == replace)
            continue;
        if (!smf_sess_is_s2b(sess) ||
            ogs_strcasecmp(sess->session.name, apn) != 0)
            continue;
        if (sess_releasing(sess))
            continue;

        if (!replace && smf_self()->s2b.replace_cross_peer &&
            OGS_FSM_CHECK(&sess->sm, smf_gsm_state_operational) &&
            !pending_replacer(sess) && peer_changed(sess, gnode)) {
            replace = sess;
            continue;
        }

        ogs_info("OLD Session Will Release [IMSI:%s,APN:%s]",
                smf_ue->imsi_bcd, sess->session.name);
        smf_sess_remove(sess);
        goto again;
    }

    if (replace)
        ogs_info("[%s:%s] S2b replace: Create Session Request from [%s], "
                "the session from [%s] is released after the new Gx CCR-I",
                smf_ue->imsi_bcd, apn, peer_addr(gnode, buf1),
                peer_addr(replace->gnode, buf2));

    return replace;
}

static void peer_track(smf_gtp_node_t *smf_gnode);
static int peer_sessions(ogs_gtp_node_t *gnode);

void smf_s2b_sess_created(smf_sess_t *sess,
        ogs_gtp_node_t *gnode, smf_sess_t *replaced)
{
    ogs_assert(sess);
    ogs_assert(gnode);

    /* Read after ogs_gtp2_check_peer_restart() for this message */
    sess->s2b.peer_recovery_known = gnode->recovery_known;
    sess->s2b.peer_recovery = gnode->recovery_value;

    if (replaced) {
        ogs_assert(replaced != sess);
        replaced->s2b.replaced_by_id = sess->id;
        sess->s2b.replaces_id = replaced->id;
    }

    if (smf_self()->s2b.path_failure_hold && gnode->data_ptr)
        peer_track(gnode->data_ptr);
}

void smf_s2b_release_replaced(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *old = NULL;
    char buf[OGS_ADDRSTRLEN];

    ogs_assert(sess);

    if (sess->s2b.replaces_id == OGS_INVALID_POOL_ID)
        return;

    old = smf_sess_find_by_id(sess->s2b.replaces_id);
    sess->s2b.replaces_id = OGS_INVALID_POOL_ID;
    if (!old || old->s2b.replaced_by_id != sess->id)
        return;
    old->s2b.replaced_by_id = OGS_INVALID_POOL_ID;

    smf_ue = smf_ue_find_by_id(old->smf_ue_id);
    ogs_assert(smf_ue);

    if (release_local(old))
        ogs_info("[%s:%s] S2b replace: Gx CCR-I of the new session "
                "succeeded, the session from [%s] is released locally "
                "(PFCP, Gx CCR-T, S6b STR; nothing on S2b)",
                smf_ue->imsi_bcd, old->session.name,
                peer_addr(old->gnode, buf));
    else
        ogs_warn("[%s:%s] S2b replace: the session from [%s] is no "
                "longer operational, left to finish on its own",
                smf_ue->imsi_bcd, old->session.name,
                peer_addr(old->gnode, buf));
}

/*
 * The session that holds the same UE address now (it asked for it, so it
 * has a static copy) takes over the pool slot; sess gets the copy, which
 * smf_sess_remove() frees without touching the pool.
 */
void smf_s2b_sess_remove_ue_ip(smf_sess_t *sess)
{
    smf_sess_t *owner = NULL;
    ogs_pfcp_ue_ip_t *ue_ip = NULL;
    char buf[OGS_ADDRSTRLEN];

    ogs_assert(sess);

    if (!smf_s2b_enabled())
        return;

    if (sess->ipv4 && !sess->ipv4->static_ip) {
        owner = ogs_hash_get(smf_self()->ipv4_hash,
                sess->ipv4->addr, OGS_IPV4_LEN);
        if (owner && owner != sess && owner->ipv4 &&
            owner->ipv4->static_ip &&
            owner->ipv4->addr[0] == sess->ipv4->addr[0]) {
            ue_ip = owner->ipv4;
            owner->ipv4 = sess->ipv4;
            sess->ipv4 = ue_ip;
            ogs_info("UE IPv4[%s] stays allocated to the session "
                    "that took it over", OGS_INET_NTOP(&owner->ipv4->addr, buf));
        }
    }
    if (sess->ipv6 && !sess->ipv6->static_ip) {
        owner = ogs_hash_get(smf_self()->ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3);
        if (owner && owner != sess && owner->ipv6 &&
            owner->ipv6->static_ip &&
            memcmp(owner->ipv6->addr, sess->ipv6->addr,
                OGS_IPV6_DEFAULT_PREFIX_LEN >> 3) == 0) {
            ue_ip = owner->ipv6;
            owner->ipv6 = sess->ipv6;
            sess->ipv6 = ue_ip;
            ogs_info("UE IPv6[%s] stays allocated to the session "
                    "that took it over",
                    OGS_INET6_NTOP(&owner->ipv6->addr, buf));
        }
    }
}

void smf_s2b_sess_unlink(smf_sess_t *sess)
{
    smf_sess_t *other = NULL;

    ogs_assert(sess);

    if (sess->s2b.replaces_id != OGS_INVALID_POOL_ID) {
        /* The new session failed: the old one stays. Its address lookups
         * were taken by the new session; give them back. */
        other = smf_sess_find_by_id(sess->s2b.replaces_id);
        if (other && other != sess &&
            other->s2b.replaced_by_id == sess->id) {
            other->s2b.replaced_by_id = OGS_INVALID_POOL_ID;
            if (other->ipv4 && !ogs_hash_get(smf_self()->ipv4_hash,
                        other->ipv4->addr, OGS_IPV4_LEN))
                ogs_hash_set(smf_self()->ipv4_hash,
                        other->ipv4->addr, OGS_IPV4_LEN, other);
            if (other->ipv6 && !ogs_hash_get(smf_self()->ipv6_hash,
                        other->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3))
                ogs_hash_set(smf_self()->ipv6_hash, other->ipv6->addr,
                        OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, other);
        }
        sess->s2b.replaces_id = OGS_INVALID_POOL_ID;
    }

    if (sess->s2b.replaced_by_id != OGS_INVALID_POOL_ID) {
        other = smf_sess_find_by_id(sess->s2b.replaced_by_id);
        if (other && other != sess && other->s2b.replaces_id == sess->id)
            other->s2b.replaces_id = OGS_INVALID_POOL_ID;
        sess->s2b.replaced_by_id = OGS_INVALID_POOL_ID;
    }
}

/*
 * Release the S2b sessions of gnode locally. With old_incarnation_only,
 * only those created before its Restart Counter changed; skip_ue/skip_apn
 * name the session the Create Session Request being handled replaces.
 * Sessions about to be released by their replacer, and sessions in the
 * middle of a procedure, are left alone.
 */
static int peer_release(ogs_gtp_node_t *gnode, bool old_incarnation_only,
        smf_ue_t *skip_ue, const char *skip_apn)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL, *next = NULL;
    int released = 0;

    ogs_assert(gnode);

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue) {
        ogs_list_for_each_safe(&smf_ue->sess_list, next, sess) {
            if (sess->gnode != gnode || !smf_sess_is_s2b(sess))
                continue;
            if (old_incarnation_only && !from_old_incarnation(sess, gnode))
                continue;
            if (skip_ue == smf_ue && skip_apn &&
                ogs_strcasecmp(sess->session.name, skip_apn) == 0)
                continue;
            if (pending_replacer(sess))
                continue;
            if (release_local(sess))
                released++;
        }
    }

    return released;
}

void smf_s2b_peer_restarted(
        smf_gtp_node_t *smf_gnode, ogs_gtp2_message_t *message)
{
    ogs_gtp_node_t *gnode = NULL;
    smf_ue_t *skip_ue = NULL;
    char apn[OGS_MAX_APN_LEN+1];
    char buf[OGS_ADDRSTRLEN];
    int released;

    ogs_assert(smf_gnode);
    ogs_assert(message);
    gnode = smf_gnode->gnode;
    ogs_assert(gnode);

    /* Not an S2b peer (an SGW-C), or none of its sessions are left */
    if (!smf_self()->s2b.peer_restart_cleanup || peer_sessions(gnode) == 0)
        return;

    /*
     * The first message of the new incarnation is often the Create Session
     * Request of a phone that attaches again. With replace_cross_peer its
     * old session is released after the new Gx CCR-I, like any replace.
     */
    if (message->h.type == OGS_GTP2_CREATE_SESSION_REQUEST_TYPE &&
        smf_self()->s2b.replace_cross_peer) {
        ogs_gtp2_create_session_request_t *req =
            &message->create_session_request;

        if (req->imsi.presence && req->imsi.data &&
            req->imsi.len > 0 && req->imsi.len <= OGS_MAX_IMSI_LEN &&
            req->access_point_name.presence &&
            req->access_point_name.data &&
            ogs_fqdn_parse(apn, req->access_point_name.data,
                ogs_min(req->access_point_name.len, OGS_MAX_APN_LEN)) > 0)
            skip_ue = smf_ue_find_by_imsi(req->imsi.data, req->imsi.len);
    }

    released = peer_release(gnode, true, skip_ue, skip_ue ? apn : NULL);

    ogs_warn("S2b GTP-C peer [%s] restarted : [%d] session(s) of its "
            "previous incarnation released locally",
            peer_addr(gnode, buf), released);
}

/*
 * Path management (TS 23.007 20.2.1). The T3/N3 retransmission of the
 * Echo Request is the GTP transaction's own (time.message.duration); the
 * callback runs when the N3-th try is unanswered.
 */
static void echo_timeout(ogs_gtp_xact_t *xact, void *data)
{
    smf_gtp_node_t *smf_gnode = NULL;
    char buf[OGS_ADDRSTRLEN];

    /* Through the node, which drops the pointer when freed */
    ogs_assert(xact);
    if (!xact->gnode || !(smf_gnode = xact->gnode->data_ptr))
        return;

    smf_gnode->s2b.echo_in_flight = false;
    if (!smf_gnode->s2b.tracked || smf_gnode->s2b.path_down)
        return;

    smf_gnode->s2b.path_down = true;
    ogs_warn("S2b GTP-C path to [%s] failed: no Echo Response after "
            "[%d] tries; its sessions are released locally in [%lld s] "
            "unless the peer is heard",
            peer_addr(smf_gnode->gnode, buf),
            ogs_local_conf()->time.message.gtp.n3_response_rcount,
            (long long)ogs_time_to_sec(smf_self()->s2b.path_failure_hold));
    ogs_timer_start(smf_gnode->s2b.t_hold,
            smf_self()->s2b.path_failure_hold);
}

static void send_echo_request(smf_gtp_node_t *smf_gnode)
{
    int rv;
    ogs_gtp_node_t *gnode = smf_gnode->gnode;
    ogs_gtp2_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_gtp_xact_t *xact = NULL;

    ogs_assert(gnode);

    memset(&h, 0, sizeof(ogs_gtp2_header_t));
    h.type = OGS_GTP2_ECHO_REQUEST_TYPE;
    h.teid = 0;

    /* The Recovery IE carries our Restart Counter (0 if disabled) */
    pkbuf = ogs_gtp2_build_echo_request(h.type, 0, 0);
    if (!pkbuf) {
        ogs_error("ogs_gtp2_build_echo_request() failed");
        return;
    }

    xact = ogs_gtp_xact_local_create(gnode, &h, pkbuf, echo_timeout, NULL);
    if (!xact) {
        ogs_error("ogs_gtp_xact_local_create() failed");
        return;
    }

    gnode->recovery_sent = true;
    smf_gnode->s2b.echo_in_flight = true;

    rv = ogs_gtp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);
}

static void peer_track(smf_gtp_node_t *smf_gnode)
{
    char buf[OGS_ADDRSTRLEN];

    ogs_assert(smf_gnode);

    if (smf_gnode->s2b.tracked)
        return;

    if (!smf_gnode->s2b.t_echo) {
        smf_gnode->s2b.t_echo = ogs_timer_add(ogs_app()->timer_mgr,
                smf_timer_s2b_echo, smf_gnode);
        if (!smf_gnode->s2b.t_echo) {
            ogs_error("ogs_timer_add() failed");
            return;
        }
    }
    if (!smf_gnode->s2b.t_hold) {
        smf_gnode->s2b.t_hold = ogs_timer_add(ogs_app()->timer_mgr,
                smf_timer_s2b_path_failure_hold, smf_gnode);
        if (!smf_gnode->s2b.t_hold) {
            ogs_error("ogs_timer_add() failed");
            return;
        }
    }

    smf_gnode->s2b.tracked = true;
    smf_gnode->s2b.path_down = false;
    ogs_timer_start(smf_gnode->s2b.t_echo, smf_self()->s2b.echo_interval);

    ogs_info("S2b GTP-C peer [%s]: Echo Request every [%lld s], "
            "path failure hold [%lld s]", peer_addr(smf_gnode->gnode, buf),
            (long long)ogs_time_to_sec(smf_self()->s2b.echo_interval),
            (long long)ogs_time_to_sec(smf_self()->s2b.path_failure_hold));
}

static void peer_untrack(smf_gtp_node_t *smf_gnode)
{
    smf_gnode->s2b.tracked = false;
    smf_gnode->s2b.path_down = false;
    if (smf_gnode->s2b.t_echo)
        ogs_timer_stop(smf_gnode->s2b.t_echo);
    if (smf_gnode->s2b.t_hold)
        ogs_timer_stop(smf_gnode->s2b.t_hold);
}

static int peer_sessions(ogs_gtp_node_t *gnode)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;
    int count = 0;

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue) {
        ogs_list_for_each(&smf_ue->sess_list, sess) {
            if (sess->gnode == gnode && smf_sess_is_s2b(sess) &&
                !sess_releasing(sess))
                count++;
        }
    }

    return count;
}

void smf_s2b_peer_heard(smf_gtp_node_t *smf_gnode)
{
    char buf[OGS_ADDRSTRLEN];

    if (!smf_gnode || !smf_gnode->s2b.path_down)
        return;

    smf_gnode->s2b.path_down = false;
    if (smf_gnode->s2b.t_hold)
        ogs_timer_stop(smf_gnode->s2b.t_hold);

    ogs_warn("S2b GTP-C path to [%s] restored",
            peer_addr(smf_gnode->gnode, buf));
}

void smf_s2b_handle_echo_response(ogs_gtp_xact_t *xact)
{
    smf_gtp_node_t *smf_gnode = NULL;
    int rv;

    ogs_assert(xact);

    /* Only the S2b path management sends Echo Requests. The Recovery IE
     * of an Echo Response is not used (ogs_gtp2_check_peer_restart()). */
    if (xact->gnode)
        smf_gnode = xact->gnode->data_ptr;
    if (smf_gnode)
        smf_gnode->s2b.echo_in_flight = false;

    rv = ogs_gtp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);
}

void smf_s2b_handle_timer(smf_event_t *e)
{
    smf_gtp_node_t *smf_gnode = NULL;
    char buf[OGS_ADDRSTRLEN];
    int released;

    ogs_assert(e);
    smf_gnode = e->gnode;
    ogs_assert(smf_gnode);
    ogs_assert(smf_gnode->gnode);

    switch (e->h.timer_id) {
    case SMF_TIMER_S2B_ECHO:
        if (!smf_gnode->s2b.tracked)
            break;
        if (peer_sessions(smf_gnode->gnode) == 0) {
            ogs_info("S2b GTP-C peer [%s]: no sessions left, "
                    "Echo Requests stopped",
                    peer_addr(smf_gnode->gnode, buf));
            peer_untrack(smf_gnode);
            break;
        }
        if (!smf_gnode->s2b.echo_in_flight)
            send_echo_request(smf_gnode);
        ogs_timer_start(smf_gnode->s2b.t_echo,
                smf_self()->s2b.echo_interval);
        break;

    case SMF_TIMER_S2B_PATH_FAILURE_HOLD:
        if (!smf_gnode->s2b.tracked || !smf_gnode->s2b.path_down)
            break;
        released = peer_release(smf_gnode->gnode, false, NULL, NULL);
        ogs_warn("S2b GTP-C path to [%s] still down after [%lld s] : "
                "[%d] session(s) released locally",
                peer_addr(smf_gnode->gnode, buf),
                (long long)ogs_time_to_sec(
                    smf_self()->s2b.path_failure_hold),
                released);
        break;

    default:
        ogs_error("Unknown timer[%s:%d]",
                smf_timer_get_name(e->h.timer_id), e->h.timer_id);
        break;
    }
}

void smf_s2b_gnode_final(smf_gtp_node_t *smf_gnode)
{
    ogs_assert(smf_gnode);

    if (smf_gnode->s2b.t_echo)
        ogs_timer_delete(smf_gnode->s2b.t_echo);
    smf_gnode->s2b.t_echo = NULL;
    if (smf_gnode->s2b.t_hold)
        ogs_timer_delete(smf_gnode->s2b.t_hold);
    smf_gnode->s2b.t_hold = NULL;
}
