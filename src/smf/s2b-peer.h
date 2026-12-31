/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef SMF_S2B_PEER_H
#define SMF_S2B_PEER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Sessions whose GTP-C peer is an ePDG (S2b, RAT type WLAN), with two or
 * more ePDG nodes serving at the same time. Configured with smf.s2b in
 * smf.yaml; every option is off by default and then nothing here changes
 * the SMF's behaviour. See docs/_docs/guide/05-s2b-peer-handling.md.
 *
 * Sessions whose GTP-C peer is a TWAN (S2a, trusted WLAN, s2a.c) are
 * handled the same way with smf.s2a, apart from the S2b ones: a session is
 * only ever compared with, replaced by or released with sessions of its
 * own access (the access argument, SMF_GTP_ACCESS_S2B or _S2A).
 */

bool smf_sess_is_s2b(smf_sess_t *sess);
bool smf_sess_is_s2a(smf_sess_t *sess);
bool smf_s2b_enabled(void);
bool smf_s2a_enabled(void);
bool smf_s2b_access_enabled(uint8_t access);

/* smf.s2b (access S2b) or smf.s2a (access S2a) in smf.yaml */
int smf_s2b_parse_config(ogs_yaml_iter_t *s2b_iter, uint8_t access);
int smf_s2b_validate_config(void);

/*
 * A Create Session Request from gnode for an IMSI+APN that already has S2b
 * (S2a) sessions (only called when smf_s2b_access_enabled(access)).
 * Sessions already being released are kept and finish on their own. With
 * replace_cross_peer, an operational session of another peer of the same
 * access (or of an earlier incarnation of the same peer) is returned: the
 * new session releases it locally once its Gx CCR-I has succeeded. Any
 * other colliding session of that access is removed at once, as before.
 * Returns the session to replace, or NULL.
 */
smf_sess_t *smf_s2b_resolve_collision(smf_ue_t *smf_ue, const char *apn,
        uint8_t access, ogs_gtp_node_t *gnode);

/* New S2b or S2a session from gnode: link the session it replaces (may be
 * NULL), note the peer's Restart Counter and start path management. */
void smf_s2b_sess_created(smf_sess_t *sess,
        ogs_gtp_node_t *gnode, smf_sess_t *replaced);

/* The new session's Gx CCR-I (and S6b, Gy) succeeded: release the session
 * it replaces locally (PFCP delete, then Gx CCR-T and S6b STR; nothing is
 * sent on S2b or S2a). */
void smf_s2b_release_replaced(smf_sess_t *sess);

/* From smf_sess_remove(): before the UE addresses are freed, and after. */
void smf_s2b_sess_remove_ue_ip(smf_sess_t *sess);
void smf_s2b_sess_unlink(smf_sess_t *sess);

/* GTP-C path management and restart of S2b and S2a peers (TS 23.007) */
void smf_s2b_peer_heard(smf_gtp_node_t *smf_gnode);
void smf_s2b_peer_restarted(
        smf_gtp_node_t *smf_gnode, ogs_gtp2_message_t *message);
void smf_s2b_handle_echo_response(ogs_gtp_xact_t *xact);
void smf_s2b_handle_timer(smf_event_t *e);
void smf_s2b_gnode_final(smf_gtp_node_t *smf_gnode);

#ifdef __cplusplus
}
#endif

#endif /* SMF_S2B_PEER_H */
