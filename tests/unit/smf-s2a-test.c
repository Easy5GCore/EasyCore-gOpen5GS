/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * S2a (trusted WLAN, TWAN) and S2b (ePDG) in the SMF without a database:
 * the access of a Create Session Request, including the exact frame of a
 * TWAG, and the Create Session Response the SMF builds for each access.
 * The S2b response is compared byte by byte with the one the SMF built
 * before S2a support (commit d04424c89) for the same session.
 */

#include "smf/context.h"
#include "smf/s5c-build.h"
#include "smf/s2a.h"
#include "core/abts.h"
#include "twag-frame.h"

#define TEST_SMF_GTPC_IPV4      "127.0.0.4"
#define TEST_SMF_GTPU_IPV4      "127.0.0.7"
#define TEST_UE_IPV4            "10.30.100.2"
#define TEST_SUBNET             "10.30.100.0"
#define TEST_SUBNET_PREFIXLEN   "22"
#define TEST_GATEWAY            "10.30.100.1"
#define TEST_SMF_C_TEID         0x01020304
#define TEST_SMF_U_TEID         0x0a0b0c0d

/* PCO and APCO of the request: P-CSCF IPv4 and DNS IPv4 Address Request */
static uint8_t test_pco[] = { 0x80, 0x00, 0x0c, 0x00, 0x00, 0x0d, 0x00 };

/*
 * smf_s5c_build_create_session_response() of commit d04424c89 (before S2a)
 * for the S2b session of build_sess(): Cause, PGW S2b GTP-C F-TEID
 * (instance 1, type 32), PAA, PCO and APCO (P-CSCF and DNS), Bearer
 * Context (EBI, Cause, S2b-U PGW F-TEID instance 4 type 33, Charging ID).
 */
#define TEST_S2B_RESPONSE_HEX \
    "02000200100057000901a0010203047f0000044f000500010a1e64024e0016008000" \
    "0c040a14640a000d040a146406000d040a1464075d00200049000100055700090" \
    "4a10a0b0c0d7f0000070200020010005e00040000000007a3001600800" \
    "00c040a14640a000d040a146406000d040a146407"

static struct {
    ogs_sockaddr_t *gtpc_addr;
    ogs_sockaddr_t *gtpu_addr;
    ogs_pfcp_subnet_t subnet;
    ogs_pfcp_ue_ip_t ue_ip;
    smf_bearer_t bearer;
    smf_sess_t sess;
} t;

/* An S2b or S2a session with one bearer, as after its PFCP establishment */
static smf_sess_t *build_sess(uint8_t gtp_access)
{
    memset(&t.subnet, 0, sizeof(t.subnet));
    ogs_assert(OGS_OK == ogs_ipsubnet(&t.subnet.sub,
                TEST_SUBNET, TEST_SUBNET_PREFIXLEN));
    ogs_assert(OGS_OK == ogs_ipsubnet(&t.subnet.gw, TEST_GATEWAY, NULL));
    t.subnet.family = AF_INET;
    t.subnet.prefixlen = atoi(TEST_SUBNET_PREFIXLEN);

    memset(&t.ue_ip, 0, sizeof(t.ue_ip));
    ogs_assert(1 == inet_pton(AF_INET, TEST_UE_IPV4, &t.ue_ip.addr[0]));
    t.ue_ip.subnet = &t.subnet;

    memset(&t.bearer, 0, sizeof(t.bearer));
    t.bearer.ebi = 5;
    t.bearer.pgw_s5u_teid = TEST_SMF_U_TEID;
    t.bearer.pgw_s5u_addr = t.gtpu_addr;

    memset(&t.sess, 0, sizeof(t.sess));
    t.sess.epc = true;
    t.sess.gtp.version = 2;
    t.sess.gtp_rat_type = OGS_GTP2_RAT_TYPE_WLAN;
    t.sess.gtp_access = gtp_access;
    t.sess.s2a.transparent = true;
    t.sess.smf_n4_teid = TEST_SMF_C_TEID;
    t.sess.ue_session_type = OGS_PDU_SESSION_TYPE_IPV4;
    t.sess.session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    t.sess.paa.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    t.sess.paa.addr = t.ue_ip.addr[0];
    t.sess.ipv4 = &t.ue_ip;
    t.sess.charging.id = 7;
    t.sess.gtp.ue_pco.presence = 1;
    t.sess.gtp.ue_pco.data = test_pco;
    t.sess.gtp.ue_pco.len = sizeof(test_pco);
    t.sess.gtp.ue_apco.presence = 1;
    t.sess.gtp.ue_apco.data = test_pco;
    t.sess.gtp.ue_apco.len = sizeof(test_pco);
    ogs_list_add(&t.sess.bearer_list, &t.bearer);

    return &t.sess;
}

/* The message body with a GTPv2-C header in front, for the parser */
static ogs_pkbuf_t *frame(uint8_t type, uint8_t *body, int len)
{
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, TEST_GTP2_HEADER_LEN + len);
    uint8_t *p = NULL;

    ogs_assert(pkbuf);
    p = ogs_pkbuf_put(pkbuf, TEST_GTP2_HEADER_LEN + len);
    memset(p, 0, TEST_GTP2_HEADER_LEN);
    p[0] = 0x48;
    p[1] = type;
    p[2] = (len + 8) >> 8;
    p[3] = (len + 8);
    memcpy(p + TEST_GTP2_HEADER_LEN, body, len);

    return pkbuf;
}

static void test_access_twag_frame(abts_case *tc, void *data)
{
    uint8_t buf[256];
    int len;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_gtp2_message_t msg;
    ogs_gtp2_create_session_request_t *req = &msg.create_session_request;
    ogs_gtp2_f_teid_t *f_teid = NULL;
    uint32_t addr;

    len = strlen(TEST_TWAG_CSR_HEX) / 2;
    ogs_ascii_to_hex((char *)TEST_TWAG_CSR_HEX,
            strlen(TEST_TWAG_CSR_HEX), buf, sizeof(buf));
    pkbuf = ogs_pkbuf_alloc(NULL, len);
    ogs_assert(pkbuf);
    ogs_pkbuf_put_data(pkbuf, buf, len);

    ABTS_INT_EQUAL(tc, OGS_OK, ogs_gtp2_parse_msg(&msg, pkbuf));
    ABTS_INT_EQUAL(tc, OGS_GTP2_CREATE_SESSION_REQUEST_TYPE, msg.h.type);
    ABTS_INT_EQUAL(tc, OGS_GTP2_RAT_TYPE_WLAN, req->rat_type.u8);
    ABTS_INT_EQUAL(tc, SMF_GTP_ACCESS_S2A,
            smf_gtp2_access_of_create_session_request(req));

    /* Sender F-TEID: S2a TWAN GTP-C */
    ABTS_INT_EQUAL(tc, OGS_OK,
            ogs_gtp2_f_teid_check(&req->sender_f_teid_for_control_plane));
    f_teid = req->sender_f_teid_for_control_plane.data;
    ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_TWAN_GTP_C, f_teid->interface_type);
    ABTS_INT_EQUAL(tc, 0x11, be32toh(f_teid->teid));

    /* Bearer Context: S2a-U TWAN F-TEID at instance 6, nothing at 5 */
    ABTS_INT_EQUAL(tc, 0, req->bearer_contexts_to_be_created[0].
            s2b_u_epdg_f_teid_5.presence);
    ABTS_INT_EQUAL(tc, OGS_OK, ogs_gtp2_f_teid_check(
                &req->bearer_contexts_to_be_created[0].s2a_u_twan_f_teid_6));
    f_teid = req->bearer_contexts_to_be_created[0].s2a_u_twan_f_teid_6.data;
    ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_TWAN_GTP_U, f_teid->interface_type);
    ABTS_INT_EQUAL(tc, 0x12, be32toh(f_teid->teid));
    ogs_assert(1 == inet_pton(AF_INET, TEST_TWAG_IPV4, &addr));
    ABTS_INT_EQUAL(tc, addr, f_teid->addr);

    /* No Trusted WLAN Mode Indication: transparent single-connection mode,
     * no TWAN Identifier, no PCO */
    ABTS_INT_EQUAL(tc, 0, req->trusted_wlan_mode_indication.presence);
    ABTS_INT_EQUAL(tc, 0, req->twan_identifier.presence);
    ABTS_INT_EQUAL(tc, 0, req->protocol_configuration_options.presence);

    ogs_pkbuf_free(pkbuf);
}

/* Access of a Create Session Request built with these F-TEIDs */
static uint8_t access_of(uint8_t rat_type, bool s2b_u, bool s2a_u)
{
    ogs_gtp2_message_t msg;
    ogs_gtp2_create_session_request_t *req = &msg.create_session_request;
    ogs_gtp2_f_teid_t f_teid;
    ogs_pkbuf_t *body = NULL, *pkbuf = NULL;
    uint8_t access;

    memset(&msg, 0, sizeof(msg));
    memset(&f_teid, 0, sizeof(f_teid));
    f_teid.ipv4 = 1;
    f_teid.teid = htobe32(1);

    req->rat_type.presence = 1;
    req->rat_type.u8 = rat_type;
    req->bearer_contexts_to_be_created[0].presence = 1;
    req->bearer_contexts_to_be_created[0].eps_bearer_id.presence = 1;
    req->bearer_contexts_to_be_created[0].eps_bearer_id.u8 = 5;
    if (s2b_u) {
        req->bearer_contexts_to_be_created[0].s2b_u_epdg_f_teid_5.presence = 1;
        req->bearer_contexts_to_be_created[0].s2b_u_epdg_f_teid_5.data =
            &f_teid;
        req->bearer_contexts_to_be_created[0].s2b_u_epdg_f_teid_5.len =
            OGS_GTP2_F_TEID_IPV4_LEN;
    }
    if (s2a_u) {
        req->bearer_contexts_to_be_created[0].s2a_u_twan_f_teid_6.presence = 1;
        req->bearer_contexts_to_be_created[0].s2a_u_twan_f_teid_6.data =
            &f_teid;
        req->bearer_contexts_to_be_created[0].s2a_u_twan_f_teid_6.len =
            OGS_GTP2_F_TEID_IPV4_LEN;
    }

    msg.h.type = OGS_GTP2_CREATE_SESSION_REQUEST_TYPE;
    body = ogs_gtp2_build_msg(&msg);
    ogs_assert(body);
    pkbuf = frame(OGS_GTP2_CREATE_SESSION_REQUEST_TYPE, body->data, body->len);
    ogs_pkbuf_free(body);

    ogs_assert(OGS_OK == ogs_gtp2_parse_msg(&msg, pkbuf));
    access = smf_gtp2_access_of_create_session_request(req);
    ogs_pkbuf_free(pkbuf);

    return access;
}

static void test_access_detection(abts_case *tc, void *data)
{
    /* S2b-U ePDG F-TEID (instance 5): S2b, as before */
    ABTS_INT_EQUAL(tc, SMF_GTP_ACCESS_S2B,
            access_of(OGS_GTP2_RAT_TYPE_WLAN, true, false));
    /* S2a-U TWAN F-TEID (instance 6): S2a */
    ABTS_INT_EQUAL(tc, SMF_GTP_ACCESS_S2A,
            access_of(OGS_GTP2_RAT_TYPE_WLAN, false, true));
    /* Both: what an ePDG sent stays S2b */
    ABTS_INT_EQUAL(tc, SMF_GTP_ACCESS_S2B,
            access_of(OGS_GTP2_RAT_TYPE_WLAN, true, true));
    /* Neither: S2b, refused there for its missing F-TEID as before */
    ABTS_INT_EQUAL(tc, SMF_GTP_ACCESS_S2B,
            access_of(OGS_GTP2_RAT_TYPE_WLAN, false, false));
    /* Not WLAN: 3GPP access */
    ABTS_INT_EQUAL(tc, SMF_GTP_ACCESS_3GPP,
            access_of(OGS_GTP2_RAT_TYPE_EUTRAN, false, true));
}

static ogs_pkbuf_t *build_response(smf_sess_t *sess)
{
    return smf_s5c_build_create_session_response(
            OGS_GTP2_CREATE_SESSION_RESPONSE_TYPE, sess);
}

static void test_s2b_response_unchanged(abts_case *tc, void *data)
{
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t expected[256];
    char hex[512+1];
    int len;

    pkbuf = build_response(build_sess(SMF_GTP_ACCESS_S2B));
    ABTS_PTR_NOTNULL(tc, pkbuf);
    if (!pkbuf)
        return;

    len = strlen(TEST_S2B_RESPONSE_HEX) / 2;
    ogs_ascii_to_hex((char *)TEST_S2B_RESPONSE_HEX,
            strlen(TEST_S2B_RESPONSE_HEX), expected, sizeof(expected));
    ABTS_INT_EQUAL(tc, len, pkbuf->len);
    if (pkbuf->len != len ||
        memcmp(pkbuf->data, expected, len) != 0) {
        ogs_hex_to_ascii(pkbuf->data,
                ogs_min(pkbuf->len, 256), hex, sizeof(hex));
        ogs_error("S2b Create Session Response [%s]", hex);
        ABTS_TRUE(tc, false);
    }

    ogs_pkbuf_free(pkbuf);
}

/* The F-TEID of that instance among ies: interface type, TEID, IPv4 */
static bool f_teid_at(uint8_t *ies, int len, uint8_t instance,
        uint8_t *interface_type, uint32_t *teid, uint32_t *ipv4)
{
    int l = 0;
    uint8_t *v = test_gtp2_ie_find(
            ies, len, OGS_GTP2_F_TEID_TYPE, instance, &l);

    return test_gtp2_f_teid_read(v, l, interface_type, teid, ipv4);
}

static void test_s2a_response(abts_case *tc, void *data)
{
    ogs_pkbuf_t *s2a = NULL, *s2b = NULL, *pkbuf = NULL;
    uint8_t *bc = NULL, *v = NULL, *v2 = NULL;
    int bc_len = 0, l = 0, l2 = 0;
    uint8_t interface_type;
    uint32_t teid, ipv4, addr;
    ogs_gtp2_message_t msg;
    ogs_gtp2_create_session_response_t *rsp = &msg.create_session_response;

    s2b = build_response(build_sess(SMF_GTP_ACCESS_S2B));
    ogs_assert(s2b);
    s2a = build_response(build_sess(SMF_GTP_ACCESS_S2A));
    ABTS_PTR_NOTNULL(tc, s2a);
    if (!s2a) {
        ogs_pkbuf_free(s2b);
        return;
    }

    /* PGW S2a GTP-C F-TEID: instance 1, type 36 (TS 29.274 Table 7.2.2-1) */
    ABTS_TRUE(tc, f_teid_at(s2a->data, s2a->len, 1,
                &interface_type, &teid, &ipv4));
    ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_PGW_GTP_C, interface_type);
    ABTS_INT_EQUAL(tc, TEST_SMF_C_TEID, teid);
    ogs_assert(1 == inet_pton(AF_INET, TEST_SMF_GTPC_IPV4, &addr));
    ABTS_INT_EQUAL(tc, addr, ipv4);
    ABTS_TRUE(tc, !f_teid_at(s2a->data, s2a->len, 0,
                &interface_type, &teid, &ipv4));

    /* Bearer Context Created: S2a-U PGW F-TEID at instance 5, type 37
     * (Table 7.2.2-2); no S2b-U PGW F-TEID (instance 4) */
    bc = test_gtp2_ie_find(s2a->data, s2a->len,
            OGS_GTP2_BEARER_CONTEXT_TYPE, 0, &bc_len);
    ABTS_PTR_NOTNULL(tc, bc);
    if (bc) {
        ABTS_TRUE(tc, f_teid_at(bc, bc_len, 5,
                    &interface_type, &teid, &ipv4));
        ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_PGW_GTP_U, interface_type);
        ABTS_INT_EQUAL(tc, TEST_SMF_U_TEID, teid);
        ogs_assert(1 == inet_pton(AF_INET, TEST_SMF_GTPU_IPV4, &addr));
        ABTS_INT_EQUAL(tc, addr, ipv4);
        ABTS_TRUE(tc, !f_teid_at(bc, bc_len, 4,
                    &interface_type, &teid, &ipv4));
        ABTS_PTR_NOTNULL(tc, test_gtp2_ie_find(bc, bc_len,
                    OGS_GTP2_CHARGING_ID_TYPE, 0, NULL));
    }

    /* Trusted WLAN IPv4 Parameters: prefix length and default router */
    v = test_gtp2_ie_find(s2a->data, s2a->len, OGS_GTP2_IP4CP_TYPE, 0, &l);
    ABTS_PTR_NOTNULL(tc, v);
    ABTS_INT_EQUAL(tc, OGS_GTP2_S2A_IP4CP_LEN, l);
    if (v && l == OGS_GTP2_S2A_IP4CP_LEN) {
        ABTS_INT_EQUAL(tc, atoi(TEST_SUBNET_PREFIXLEN), v[0]);
        ogs_assert(1 == inet_pton(AF_INET, TEST_GATEWAY, &addr));
        ABTS_TRUE(tc, memcmp(v + 1, &addr, OGS_IPV4_LEN) == 0);
    }

    /* PCO and APCO answered as on S2b */
    v = test_gtp2_ie_find(s2a->data, s2a->len, OGS_GTP2_PCO_TYPE, 0, &l);
    v2 = test_gtp2_ie_find(s2b->data, s2b->len, OGS_GTP2_PCO_TYPE, 0, &l2);
    ABTS_TRUE(tc, v && v2 && l == l2 && memcmp(v, v2, l) == 0);
    v = test_gtp2_ie_find(s2a->data, s2a->len, OGS_GTP2_APCO_TYPE, 0, &l);
    v2 = test_gtp2_ie_find(s2b->data, s2b->len, OGS_GTP2_APCO_TYPE, 0, &l2);
    ABTS_TRUE(tc, v && v2 && l == l2 && memcmp(v, v2, l) == 0);

    /* No IP4CP on S2b */
    ABTS_PTR_EQUAL(tc, NULL, test_gtp2_ie_find(s2b->data, s2b->len,
                OGS_GTP2_IP4CP_TYPE, 0, NULL));

    /* The SMF's own decoder reads it back */
    pkbuf = frame(OGS_GTP2_CREATE_SESSION_RESPONSE_TYPE, s2a->data, s2a->len);
    ABTS_INT_EQUAL(tc, OGS_OK, ogs_gtp2_parse_msg(&msg, pkbuf));
    ABTS_INT_EQUAL(tc, 1, rsp->bearer_contexts_created[0].
            s2b_u_epdg_f_teid_5.presence);
    ABTS_INT_EQUAL(tc, 0, rsp->bearer_contexts_created[0].
            s12_rnc_f_teid.presence);
    ABTS_INT_EQUAL(tc, 1, rsp->trusted_wlan_ipv4_parameters.presence);
    ogs_pkbuf_free(pkbuf);

    ogs_pkbuf_free(s2a);
    ogs_pkbuf_free(s2b);
}

static void test_s2a_response_ip4cp(abts_case *tc, void *data)
{
    smf_sess_t *sess = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    /* Single-connection mode: the UE gets its address by WLCP, no IP4CP */
    sess = build_sess(SMF_GTP_ACCESS_S2A);
    sess->s2a.transparent = false;
    pkbuf = build_response(sess);
    ogs_assert(pkbuf);
    ABTS_PTR_EQUAL(tc, NULL, test_gtp2_ie_find(pkbuf->data, pkbuf->len,
                OGS_GTP2_IP4CP_TYPE, 0, NULL));
    ogs_pkbuf_free(pkbuf);

    /* No smf.session gateway: no default router to give */
    sess = build_sess(SMF_GTP_ACCESS_S2A);
    t.subnet.gw = t.subnet.sub;
    pkbuf = build_response(sess);
    ogs_assert(pkbuf);
    ABTS_PTR_EQUAL(tc, NULL, test_gtp2_ie_find(pkbuf->data, pkbuf->len,
                OGS_GTP2_IP4CP_TYPE, 0, NULL));
    ogs_pkbuf_free(pkbuf);
}

static void setup(void)
{
    ogs_log_install_domain(&__smf_log_domain, "smf", OGS_LOG_ERROR);
    ogs_log_install_domain(&__ogs_gtp_domain, "gtp", OGS_LOG_ERROR);
    ogs_log_install_domain(&__ogs_tlv_domain, "tlv", OGS_LOG_ERROR);

    ogs_assert(OGS_OK == ogs_getaddrinfo(&t.gtpc_addr, AF_INET,
                TEST_SMF_GTPC_IPV4, OGS_GTPV2_C_UDP_PORT, 0));
    ogs_assert(OGS_OK == ogs_getaddrinfo(&t.gtpu_addr, AF_INET,
                TEST_SMF_GTPU_IPV4, OGS_GTPV1_U_UDP_PORT, 0));
    ogs_gtp_self()->gtpc_addr = t.gtpc_addr;
    ogs_gtp_self()->gtpc_addr6 = NULL;

    smf_self()->dns[0] = "10.20.100.6";
    smf_self()->dns[1] = "10.20.100.7";
    smf_self()->p_cscf[0] = (char *)"10.20.100.10";
    smf_self()->num_of_p_cscf = 1;
}

abts_suite *test_smf_s2a(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    setup();

    abts_run_test(suite, test_access_twag_frame, NULL);
    abts_run_test(suite, test_access_detection, NULL);
    abts_run_test(suite, test_s2b_response_unchanged, NULL);
    abts_run_test(suite, test_s2a_response, NULL);
    abts_run_test(suite, test_s2a_response_ip4cp, NULL);

    ogs_gtp_self()->gtpc_addr = NULL;
    ogs_freeaddrinfo(t.gtpc_addr);
    ogs_freeaddrinfo(t.gtpu_addr);

    return suite;
}
