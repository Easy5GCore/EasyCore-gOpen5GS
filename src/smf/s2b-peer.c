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
 * Only S2b sessions (EPC, GTPv2, RAT type WLAN from an ePDG) and S2b peers
 * (GTP-C nodes that created such sessions) are concerned. The UE address of
 * a released session that another session now holds is handed to that
 * session instead of being freed.
 *
 * S2a sessions (RAT type WLAN from a TWAN, trusted WLAN, s2a.c) and their
 * peers are handled the same way under smf.s2a, with the same options, all
 * off by default. The two accesses are never mixed: TS 29.274 7.2.1 keys a
 * PDN connection by [IMSI, EPS Bearer ID, Interface type], so a TWAN
 * session never replaces an ePDG session of the same UE and APN or the
 * other way round, and a peer's restart or path failure releases only the
 * sessions of its own access.
 */

#include "s2b-peer.h"
#include "s2a.h"

/* S2b or S2a session (EPC, GTPv2, RAT type WLAN) of the given access */
static bool sess_of_access(smf_sess_t *sess, uint8_t access)
{
    return sess && sess->epc && sess->gtp.version == 2 &&
        sess->gtp_rat_type == OGS_GTP2_RAT_TYPE_WLAN &&
        sess->gtp_access == access;
}

bool smf_sess_is_s2b(smf_sess_t *sess)
{
    return sess_of_access(sess, SMF_GTP_ACCESS_S2B);
}

bool smf_sess_is_s2a(smf_sess_t *sess)
{
    return sess_of_access(sess, SMF_GTP_ACCESS_S2A);
}

/* smf.s2b or smf.s2a */
static smf_wlan_peer_config_t *config_of(uint8_t access)
{
    ogs_assert(access == SMF_GTP_ACCESS_S2B ||
            access == SMF_GTP_ACCESS_S2A);
    return access == SMF_GTP_ACCESS_S2A ?
        &smf_self()->s2a : &smf_self()->s2b;
}

static const char *config_key(uint8_t access)
{
    return access == SMF_GTP_ACCESS_S2A ? "s2a" : "s2b";
}

bool smf_s2b_access_enabled(uint8_t access)
{
    smf_wlan_peer_config_t *config = config_of(access);

    return config->replace_cross_peer ||
        config->peer_restart_cleanup ||
        config->path_failure_hold > 0;
}

bool smf_s2b_enabled(void)
{
    return smf_s2b_access_enabled(SMF_GTP_ACCESS_S2B);
}

bool smf_s2a_enabled(void)
{
    return smf_s2b_access_enabled(SMF_GTP_ACCESS_S2A);
}

static int parse_seconds(const char *section, const char *key,
        const char *v, long min, ogs_time_t *out)
{
    char *end = NULL;
    long n;

    if (!v || !*v) {
        ogs_error("smf.%s.%s: no value", section, key);
        return OGS_ERROR;
    }
    errno = 0;
    n = strtol(v, &end, 10);
    if (errno || !end || *end || n < min || n > 86400) {
        ogs_error("smf.%s.%s: [%s] is not a number of seconds "
                "(%ld to 86400)", section, key, v, min);
        return OGS_ERROR;
    }
    *out = ogs_time_from_sec(n);
    return OGS_OK;
}

int smf_s2b_parse_config(ogs_yaml_iter_t *s2b_iter, uint8_t access)
{
    smf_wlan_peer_config_t *config = config_of(access);
    const char *section = config_key(access);

    ogs_assert(s2b_iter);

    while (ogs_yaml_iter_next(s2b_iter)) {
        const char *s2b_key = ogs_yaml_iter_key(s2b_iter);
        ogs_assert(s2b_key);
        if (!strcmp(s2b_key, "replace_cross_peer")) {
            config->replace_cross_peer = ogs_yaml_iter_bool(s2b_iter);
        } else if (!strcmp(s2b_key, "peer_restart_cleanup")) {
            config->peer_restart_cleanup = ogs_yaml_iter_bool(s2b_iter);
        } else if (!strcmp(s2b_key, "path_failure_hold")) {
            if (parse_seconds(section, s2b_key,
                        ogs_yaml_iter_value(s2b_iter), 0,
                        &config->path_failure_hold) != OGS_OK)
                return OGS_ERROR;
        } else if (!strcmp(s2b_key, "echo_interval")) {
            if (parse_seconds(section, s2b_key,
                        ogs_yaml_iter_value(s2b_iter), 1,
                        &config->echo_interval) != OGS_OK)
                return OGS_ERROR;
        } else
            ogs_warn("unknown key `%s`", s2b_key);
    }

    return OGS_OK;
}

static void validate_access_config(uint8_t access)
{
    smf_wlan_peer_config_t *config = config_of(access);
    const char *section = config_key(access);

    if (config->path_failure_hold &&
        config->echo_interval < ogs_time_from_sec(60))
        ogs_warn("smf.%s.echo_interval [%lld s] is shorter than 60 s: "
                "TS 23.007 clause 20.1 sends an Echo Request at most every "
                "60 s on each path", section,
                (long long)ogs_time_to_sec(config->echo_interval));

    if (config->peer_restart_cleanup &&
        !ogs_gtp_restart_counter_enabled())
        ogs_warn("smf.%s.peer_restart_cleanup has no effect: with "
                "smf.gtpc.restart_counter false, peer restarts are not "
                "detected", section);

    if (smf_s2b_access_enabled(access))
        ogs_info("%s peers: replace_cross_peer [%s] "
                "peer_restart_cleanup [%s] path_failure_hold [%lld s] "
                "echo_interval [%lld s]", smf_gtp_access_name(access),
                config->replace_cross_peer ? "true" : "false",
                config->peer_restart_cleanup ? "true" : "false",
                (long long)ogs_time_to_sec(config->path_failure_hold),
                (long long)ogs_time_to_sec(config->echo_interval));
}

int smf_s2b_validate_config(void)
{
    validate_access_config(SMF_GTP_ACCESS_S2B);
    validate_access_config(SMF_GTP_ACCESS_S2A);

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

smf_sess_t *smf_s2b_resolve_collision(smf_ue_t *smf_ue, const char *apn,
        uint8_t access, ogs_gtp_node_t *gnode)
{
    smf_sess_t *sess = NULL, *replace = NULL;
    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    ogs_assert(smf_ue);
    ogs_assert(apn);
    ogs_assert(gnode);

    /* Newest first: removing a newer session that was about to replace an
     * older one makes the older one a candidate again. Sessions of the
     * other access are other PDN connections. */
again:
    ogs_list_reverse_for_each(&smf_ue->sess_list, sess) {
        if (sess == replace)
            continue;
        if (!sess_of_access(sess, access) ||
            ogs_strcasecmp(sess->session.name, apn) != 0)
            continue;
        if (sess_releasing(sess))
            continue;

        if (!replace && config_of(access)->replace_cross_peer &&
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
        ogs_info("[%s:%s] %s replace: Create Session Request from [%s], "
                "the session from [%s] is released after the new Gx CCR-I",
                smf_ue->imsi_bcd, apn, smf_gtp_access_name(access),
                peer_addr(gnode, buf1), peer_addr(replace->gnode, buf2));

    return replace;
}

static void peer_track(smf_gtp_node_t *smf_gnode, uint8_t access);
static int peer_sessions(ogs_gtp_node_t *gnode, uint8_t access);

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

    if ((sess->gtp_access == SMF_GTP_ACCESS_S2B ||
         sess->gtp_access == SMF_GTP_ACCESS_S2A) &&
        config_of(sess->gtp_access)->path_failure_hold && gnode->data_ptr)
        peer_track(gnode->data_ptr, sess->gtp_access);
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
        ogs_info("[%s:%s] %s replace: Gx CCR-I of the new session "
                "succeeded, the session from [%s] is released locally "
                "(PFCP, Gx CCR-T, S6b STR; nothing on %s)",
                smf_ue->imsi_bcd, old->session.name,
                smf_gtp_access_name(old->gtp_access),
                peer_addr(old->gnode, buf),
                smf_gtp_access_name(old->gtp_access));
    else
        ogs_warn("[%s:%s] %s replace: the session from [%s] is no "
                "longer operational, left to finish on its own",
                smf_ue->imsi_bcd, old->session.name,
                smf_gtp_access_name(old->gtp_access),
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

    if (!smf_s2b_enabled() && !smf_s2a_enabled())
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
 * Release the S2b (S2a) sessions of gnode locally. With
 * old_incarnation_only, only those created before its Restart Counter
 * changed; skip_ue/skip_apn name the session the Create Session Request
 * being handled replaces. Sessions about to be released by their replacer,
 * and sessions in the middle of a procedure, are left alone.
 */
static int peer_release(ogs_gtp_node_t *gnode, uint8_t access,
        bool old_incarnation_only, smf_ue_t *skip_ue, const char *skip_apn)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL, *next = NULL;
    int released = 0;

    ogs_assert(gnode);

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue) {
        ogs_list_for_each_safe(&smf_ue->sess_list, next, sess) {
            if (sess->gnode != gnode || !sess_of_access(sess, access))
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

/* gnode restarted: release its S2b (S2a) sessions of before */
static void peer_restarted_access(ogs_gtp_node_t *gnode,
        ogs_gtp2_message_t *message, uint8_t access)
{
    smf_wlan_peer_config_t *config = config_of(access);
    smf_ue_t *skip_ue = NULL;
    char apn[OGS_MAX_APN_LEN+1];
    char buf[OGS_ADDRSTRLEN];
    int released;

    /* Not a peer of this access (an SGW-C), or none of its sessions are
     * left */
    if (!config->peer_restart_cleanup || peer_sessions(gnode, access) == 0)
        return;

    /*
     * The first message of the new incarnation is often the Create Session
     * Request of a phone that attaches again. With replace_cross_peer its
     * old session is released after the new Gx CCR-I, like any replace.
     */
    if (message->h.type == OGS_GTP2_CREATE_SESSION_REQUEST_TYPE &&
        config->replace_cross_peer) {
        ogs_gtp2_create_session_request_t *req =
            &message->create_session_request;

        if (smf_gtp2_access_of_create_session_request(req) == access &&
            req->imsi.presence && req->imsi.data &&
            req->imsi.len > 0 && req->imsi.len <= OGS_MAX_IMSI_LEN &&
            req->access_point_name.presence &&
            req->access_point_name.data &&
            ogs_fqdn_parse(apn, req->access_point_name.data,
                ogs_min(req->access_point_name.len, OGS_MAX_APN_LEN)) > 0)
            skip_ue = smf_ue_find_by_imsi(req->imsi.data, req->imsi.len);
    }

    released = peer_release(gnode, access, true,
            skip_ue, skip_ue ? apn : NULL);

    ogs_warn("%s GTP-C peer [%s] restarted : [%d] session(s) of its "
            "previous incarnation released locally",
            smf_gtp_access_name(access), peer_addr(gnode, buf), released);
}

void smf_s2b_peer_restarted(
        smf_gtp_node_t *smf_gnode, ogs_gtp2_message_t *message)
{
    ogs_assert(smf_gnode);
    ogs_assert(message);
    ogs_assert(smf_gnode->gnode);

    peer_restarted_access(smf_gnode->gnode, message, SMF_GTP_ACCESS_S2B);
    peer_restarted_access(smf_gnode->gnode, message, SMF_GTP_ACCESS_S2A);
}

/*
 * Path management (TS 23.007 20.2.1). The T3/N3 retransmission of the
 * Echo Request is the GTP transaction's own (time.message.duration); the
 * callback runs when the N3-th try is unanswered.
 */
static void echo_timeout(ogs_gtp_xact_t *xact, void *data)
{
    smf_gtp_node_t *smf_gnode = NULL;
    smf_wlan_peer_config_t *config = NULL;
    char buf[OGS_ADDRSTRLEN];

    /* Through the node, which drops the pointer when freed */
    ogs_assert(xact);
    if (!xact->gnode || !(smf_gnode = xact->gnode->data_ptr))
        return;

    smf_gnode->s2b.echo_in_flight = false;
    if (!smf_gnode->s2b.tracked || smf_gnode->s2b.path_down)
        return;

    config = config_of(smf_gnode->s2b.access);
    smf_gnode->s2b.path_down = true;
    ogs_warn("%s GTP-C path to [%s] failed: no Echo Response after "
            "[%d] tries; its sessions are released locally in [%lld s] "
            "unless the peer is heard",
            smf_gtp_access_name(smf_gnode->s2b.access),
            peer_addr(smf_gnode->gnode, buf),
            ogs_local_conf()->time.message.gtp.n3_response_rcount,
            (long long)ogs_time_to_sec(config->path_failure_hold));
    ogs_timer_start(smf_gnode->s2b.t_hold, config->path_failure_hold);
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

/* Path management for the sessions of one access (a peer is an ePDG or a
 * TWAN): its echo_interval and path_failure_hold */
static void peer_track(smf_gtp_node_t *smf_gnode, uint8_t access)
{
    smf_wlan_peer_config_t *config = config_of(access);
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

    smf_gnode->s2b.access = access;
    smf_gnode->s2b.tracked = true;
    smf_gnode->s2b.path_down = false;
    ogs_timer_start(smf_gnode->s2b.t_echo, config->echo_interval);

    ogs_info("%s GTP-C peer [%s]: Echo Request every [%lld s], "
            "path failure hold [%lld s]", smf_gtp_access_name(access),
            peer_addr(smf_gnode->gnode, buf),
            (long long)ogs_time_to_sec(config->echo_interval),
            (long long)ogs_time_to_sec(config->path_failure_hold));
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

static int peer_sessions(ogs_gtp_node_t *gnode, uint8_t access)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;
    int count = 0;

    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue) {
        ogs_list_for_each(&smf_ue->sess_list, sess) {
            if (sess->gnode == gnode && sess_of_access(sess, access) &&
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

    ogs_warn("%s GTP-C path to [%s] restored",
            smf_gtp_access_name(smf_gnode->s2b.access),
            peer_addr(smf_gnode->gnode, buf));
}

void smf_s2b_handle_echo_response(ogs_gtp_xact_t *xact)
{
    smf_gtp_node_t *smf_gnode = NULL;
    int rv;

    ogs_assert(xact);

    /* Only the S2b/S2a path management sends Echo Requests. The Recovery
     * IE of an Echo Response is not used (ogs_gtp2_check_peer_restart()). */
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
    uint8_t access;
    char buf[OGS_ADDRSTRLEN];
    int released;

    ogs_assert(e);
    smf_gnode = e->gnode;
    ogs_assert(smf_gnode);
    ogs_assert(smf_gnode->gnode);
    access = smf_gnode->s2b.access;

    switch (e->h.timer_id) {
    case SMF_TIMER_S2B_ECHO:
        if (!smf_gnode->s2b.tracked)
            break;
        if (peer_sessions(smf_gnode->gnode, access) == 0) {
            ogs_info("%s GTP-C peer [%s]: no sessions left, "
                    "Echo Requests stopped", smf_gtp_access_name(access),
                    peer_addr(smf_gnode->gnode, buf));
            peer_untrack(smf_gnode);
            break;
        }
        if (!smf_gnode->s2b.echo_in_flight)
            send_echo_request(smf_gnode);
        ogs_timer_start(smf_gnode->s2b.t_echo,
                config_of(access)->echo_interval);
        break;

    case SMF_TIMER_S2B_PATH_FAILURE_HOLD:
        if (!smf_gnode->s2b.tracked || !smf_gnode->s2b.path_down)
            break;
        released = peer_release(
                smf_gnode->gnode, access, false, NULL, NULL);
        ogs_warn("%s GTP-C path to [%s] still down after [%lld s] : "
                "[%d] session(s) released locally",
                smf_gtp_access_name(access),
                peer_addr(smf_gnode->gnode, buf),
                (long long)ogs_time_to_sec(
                    config_of(access)->path_failure_hold),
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
