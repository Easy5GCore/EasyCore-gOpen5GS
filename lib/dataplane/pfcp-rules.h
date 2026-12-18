/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(GLBX_DP_INSIDE) && !defined(GLBX_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef GLBX_DATAPLANE_PFCP_RULES_H
#define GLBX_DATAPLANE_PFCP_RULES_H

#include "ogs-pfcp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Checks the UPF and SGW-U make before they compile PFCP rules for their
 * workers. Anything that fails one stays on the reference path. */

/* far is one of session's FARs. */
bool glbx_dp_far_owned(const ogs_pfcp_sess_t *session,
        const ogs_pfcp_far_t *far);

/* The PDR matches GTP-U on an assigned local F-TEID and removes the
 * GTP-U, UDP and IP headers. TS 29.244 clauses 8.2.3 and 8.2.64. */
bool glbx_dp_pdr_gtpu_in(const ogs_pfcp_pdr_t *pdr);

/* The outer header creation adds more than a GTP-U tunnel: IP, UDP or
 * VLAN headers, or an N6 or N19 indication. TS 29.244 clause 8.2.56. */
bool glbx_dp_extra_outer_headers(
        const ogs_pfcp_outer_header_creation_t *outer);

/* The node a FAR sends plain GTP-U to, when its address is the outer
 * header creation address and its socket is open. NULL otherwise. */
const ogs_gtp_node_t *glbx_dp_far_gtpu_peer(const ogs_pfcp_far_t *far);

#ifdef __cplusplus
}
#endif

#endif
