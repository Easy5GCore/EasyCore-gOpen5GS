/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * GTP-based S2a: trusted WLAN access through a TWAN (for Hotspot 2.0, a
 * TWAG), TS 23.402 clause 16 and TS 29.274. The TWAN sets the RAT type to
 * WLAN like an ePDG on S2b, so the access is told apart by the user plane
 * F-TEID in the bearer context of the Create Session Request: S2b-U ePDG
 * F-TEID (instance 5) or S2a-U TWAN F-TEID (instance 6), TS 29.274
 * Table 7.2.1-2.
 *
 * An S2a session follows the S2b path: S6b AAR, then Gx (and Gy), PCO,
 * APCO and ePCO answered alike, the downlink FAR towards the peer's user
 * plane F-TEID, Delete Session, Delete Bearer, and smf.s2a (s2b-peer.c)
 * for peer restarts and path failures. The differences:
 *
 * - The Create Session Response carries the S2a interface types (TS 29.274
 *   Table 8.22-1): PGW S2a GTP-C (36) at instance 1 (Table 7.2.2-1) and,
 *   in the bearer context, S2a-U PGW (37) at instance 5 (Table 7.2.2-2).
 *   A Create Bearer Request carries S2a-U PGW (37) at instance 5
 *   (Table 7.2.3-2), the response S2a-U TWAN/PGW at instances 10/11.
 * - Without a Trusted WLAN Mode Indication the TWAN uses the transparent
 *   single-connection mode (Table 7.2.1-1), where the UE knows nothing of
 *   the PDN connection: the Create Session Response then carries the
 *   Trusted WLAN IPv4 Parameters, the prefix length and default router of
 *   the UE's IPv4 subnet (Table 7.2.2-1).
 * - A new S2a session takes the UE's E-UTRAN PDN connection to the same
 *   APN over (the E-UTRAN session is deactivated, as after an S2b attach)
 *   only with the Handover Indication (TS 29.274 8.12). Otherwise it is a
 *   PDN connection of its own and the E-UTRAN one stays: a phone that
 *   joins a Hotspot 2.0 network keeps its LTE data.
 * - The Gx CCR carries AN-Trusted TRUSTED instead of UNTRUSTED.
 */

#include "s2a.h"

uint8_t smf_gtp2_access_of_create_session_request(
        ogs_gtp2_create_session_request_t *req)
{
    ogs_assert(req);

    if (req->rat_type.presence == 0 ||
        req->rat_type.u8 != OGS_GTP2_RAT_TYPE_WLAN)
        return SMF_GTP_ACCESS_3GPP;

    /* What an ePDG sent before stays S2b */
    if (req->bearer_contexts_to_be_created[0].s2b_u_epdg_f_teid_5.presence)
        return SMF_GTP_ACCESS_S2B;
    if (req->bearer_contexts_to_be_created[0].s2a_u_twan_f_teid_6.presence)
        return SMF_GTP_ACCESS_S2A;

    /* Neither: refused as an S2b request without its F-TEID, as before */
    return SMF_GTP_ACCESS_S2B;
}

/*
 * TWAN Identifier, TS 29.274 8.100: flags, SSID length, SSID, then the
 * BSSID when BSSIDI is set. Only these two are logged.
 */
static void log_twan_identifier(smf_ue_t *smf_ue, smf_sess_t *sess,
        ogs_gtp2_tlv_twan_identifier_t *twan_identifier)
{
#define TWAN_ID_BSSIDI 0x01
#define TWAN_ID_MAX_SSID_LEN 32
    const uint8_t *p = NULL;
    char ssid[TWAN_ID_MAX_SSID_LEN+1];
    char bssid[sizeof("00:00:00:00:00:00")] = "";
    int len, ssid_len, i;

    if (twan_identifier->presence == 0)
        return;

    p = twan_identifier->data;
    len = twan_identifier->len;
    if (!p || len < 2 || p[1] > TWAN_ID_MAX_SSID_LEN || 2 + p[1] > len) {
        ogs_warn("[%s:%s] Invalid TWAN Identifier [len:%d]",
                smf_ue->imsi_bcd, sess->session.name, len);
        return;
    }

    ssid_len = p[1];
    for (i = 0; i < ssid_len; i++)
        ssid[i] = (p[2+i] >= 0x20 && p[2+i] < 0x7f) ? (char)p[2+i] : '?';
    ssid[ssid_len] = '\0';

    if ((p[0] & TWAN_ID_BSSIDI) && 2 + ssid_len + 6 <= len) {
        const uint8_t *b = p + 2 + ssid_len;
        ogs_snprintf(bssid, sizeof(bssid), "%02x:%02x:%02x:%02x:%02x:%02x",
                b[0], b[1], b[2], b[3], b[4], b[5]);
    }

    ogs_info("[%s:%s] S2a TWAN SSID[%s] BSSID[%s]",
            smf_ue->imsi_bcd, sess->session.name, ssid, bssid);
}

void smf_s2a_handle_create_session_request(
        smf_sess_t *sess, ogs_gtp2_create_session_request_t *req)
{
#define TWMI_SCM 0x01
#define TWMI_MCM 0x02
    smf_ue_t *smf_ue = NULL;
    const uint8_t *twmi = NULL;

    ogs_assert(sess);
    ogs_assert(req);

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    sess->s2a.handover = false;
    if (req->indication_flags.presence &&
        req->indication_flags.data && req->indication_flags.len)
        sess->s2a.handover = ((ogs_gtp2_indication_t *)
                req->indication_flags.data)->handover_indication;

    /* No TWMI, or neither mode set: transparent single-connection mode */
    sess->s2a.transparent = true;
    if (req->trusted_wlan_mode_indication.presence &&
        req->trusted_wlan_mode_indication.len >= 1 &&
        (twmi = req->trusted_wlan_mode_indication.data) &&
        (twmi[0] & (TWMI_SCM|TWMI_MCM)))
        sess->s2a.transparent = false;

    ogs_info("[%s:%s] S2a trusted WLAN, %s mode%s",
            smf_ue->imsi_bcd, sess->session.name,
            sess->s2a.transparent ? "transparent single-connection" :
            (twmi[0] & TWMI_MCM) ? "multiple-connection" :
            "single-connection",
            sess->s2a.handover ? ", handover from 3GPP access" : "");

    log_twan_identifier(smf_ue, sess, &req->twan_identifier);
}

bool smf_s2a_is_handover(smf_sess_t *sess)
{
    ogs_assert(sess);
    return sess->gtp_access == SMF_GTP_ACCESS_S2A && sess->s2a.handover;
}

int smf_s2a_build_ip4cp(smf_sess_t *sess, uint8_t *buf)
{
    ogs_pfcp_subnet_t *subnet = NULL;

    ogs_assert(sess);
    ogs_assert(buf);

    if (sess->gtp_access != SMF_GTP_ACCESS_S2A || !sess->s2a.transparent ||
        !sess->ipv4)
        return 0;

    subnet = sess->ipv4->subnet;
    if (!subnet || subnet->family != AF_INET)
        return 0;

    /* Without smf.session.gateway, gw is the subnet address: no router */
    if (subnet->gw.sub[0] == subnet->sub.sub[0])
        return 0;

    /* TS 29.274 8.97: Subnet Prefix Length, IPv4 Default Router Address */
    buf[0] = subnet->prefixlen;
    memcpy(buf + 1, &subnet->gw.sub[0], OGS_IPV4_LEN);

    return OGS_GTP2_S2A_IP4CP_LEN;
}
