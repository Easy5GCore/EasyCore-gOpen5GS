/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef SMF_S2A_H
#define SMF_S2A_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The access of a Create Session Request: SMF_GTP_ACCESS_3GPP unless the
 * RAT type is WLAN, then S2b or S2a by the user plane F-TEID of the bearer
 * context (instance 5 or 6).
 */
uint8_t smf_gtp2_access_of_create_session_request(
        ogs_gtp2_create_session_request_t *req);

/* Create Session Request of an S2a session: mode, handover, TWAN Id */
void smf_s2a_handle_create_session_request(
        smf_sess_t *sess, ogs_gtp2_create_session_request_t *req);

/* A new S2a session takes the UE's E-UTRAN PDN connection over */
bool smf_s2a_is_handover(smf_sess_t *sess);

/*
 * Trusted WLAN IPv4 Parameters of the Create Session Response into buf
 * (OGS_GTP2_S2A_IP4CP_LEN octets). Returns the length, 0 when not sent.
 */
#define OGS_GTP2_S2A_IP4CP_LEN 5
int smf_s2a_build_ip4cp(smf_sess_t *sess, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* SMF_S2A_H */
