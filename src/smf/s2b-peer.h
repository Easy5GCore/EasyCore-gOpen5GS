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
 */

bool smf_sess_is_s2b(smf_sess_t *sess);
bool smf_s2b_enabled(void);

/* smf.s2b in smf.yaml */
int smf_s2b_parse_config(ogs_yaml_iter_t *s2b_iter);
int smf_s2b_validate_config(void);

/*
 * A Create Session Request from gnode for an IMSI+APN that already has S2b
 * sessions (only called when smf_s2b_enabled()). Sessions already being
 * released are kept and finish on their own. With replace_cross_peer, an
 * operational session of another S2b peer (or of an earlier incarnation of
 * the same peer) is returned: the new session releases it locally once its
 * Gx CCR-I has succeeded. Any other colliding session is removed at once,
 * as before. Returns the session to replace, or NULL.
 */
smf_sess_t *smf_s2b_resolve_collision(
        smf_ue_t *smf_ue, const char *apn, ogs_gtp_node_t *gnode);

/* New S2b session from gnode: link the session it replaces (may be NULL),
 * note the peer's Restart Counter and start path management. */
void smf_s2b_sess_created(smf_sess_t *sess,
        ogs_gtp_node_t *gnode, smf_sess_t *replaced);

/* The new session's Gx CCR-I (and S6b, Gy) succeeded: release the session
 * it replaces locally (PFCP delete, then Gx CCR-T and S6b STR; nothing is
 * sent on S2b). */
void smf_s2b_release_replaced(smf_sess_t *sess);

/* From smf_sess_remove(): before the UE addresses are freed, and after. */
void smf_s2b_sess_remove_ue_ip(smf_sess_t *sess);
void smf_s2b_sess_unlink(smf_sess_t *sess);

/* GTP-C path management and restart of S2b peers (TS 23.007) */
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
