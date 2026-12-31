/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * S2a (trusted WLAN, src/smf/s2a.c) next to S2b, with smf.s2a and smf.s2b
 * enabled (configs/non3gpp-s2a.yaml). The TWAN sends the exact Create
 * Session Request and Delete Session Request of a TWAG (twag-frame.h);
 * its Create Session Response is checked IE by IE, the way the TWAG
 * reads it.
 */

#include "test-common.h"
#include "test-fd-path.h"
#include "gtp-path.h"
#include "s2b-build.h"
#include "twag-frame.h"

#define TEST_SMF_GTPC_IPV4      "127.0.0.4"
#define TEST_UPF_GTPU_IPV4      "127.0.0.7"
#define TEST_SESSION_PREFIXLEN  22
#define TEST_SESSION_GATEWAY    "10.30.100.1"

typedef struct peer_s {
    ogs_socknode_t *c;
    ogs_socknode_t *u;
    ogs_gtp_node_t *gnode;      /* towards the SMF */
} peer_t;

static ogs_list_t twan_gnode_list;

/* The TWAN at TEST_TWAG_IPV4, or the harness ePDG (twan false) */
static void peer_open(peer_t *peer, bool twan)
{
    ogs_gtp_node_t *smf = ogs_list_first(&test_self()->gtpc_list);

    ogs_assert(smf);
    memset(peer, 0, sizeof(*peer));

    if (twan) {
        peer->c = test_epdg_server_addr(TEST_TWAG_IPV4, OGS_GTPV2_C_UDP_PORT);
        peer->u = test_epdg_server_addr(TEST_TWAG_IPV4, OGS_GTPV1_U_UDP_PORT);
        ogs_list_init(&twan_gnode_list);
        peer->gnode = ogs_gtp_node_add_by_addr(&twan_gnode_list, &smf->addr);
        test_echo_peer_node = peer->c;
        test_echo_peer_answer = true;
    } else {
        peer->c = test_epdg_server(OGS_GTPV2_C_UDP_PORT);
        peer->u = test_epdg_server(OGS_GTPV1_U_UDP_PORT);
        peer->gnode = smf;
    }
    ogs_assert(peer->c);
    ogs_assert(peer->u);
    ogs_assert(peer->gnode);
    ogs_assert(OGS_OK == ogs_gtp_connect(peer->c->sock, NULL, peer->gnode));
}

static void peer_close(peer_t *peer)
{
    if (test_echo_peer_node == peer->c)
        test_echo_peer_node = NULL;
    test_epdg_close(peer->c);
    test_epdg_close(peer->u);
    if (peer->gnode != ogs_list_first(&test_self()->gtpc_list))
        ogs_gtp_node_remove_all(&twan_gnode_list);
}

/* A subscriber with the APNs of new_doc (test_db_new_non3gpp() and
 * test_db_new_session() both have "internet") */
static test_ue_t *ue_add_doc(abts_case *tc, const char *msin,
        bson_t *(*new_doc)(test_ue_t *test_ue))
{
    ogs_nas_5gs_mobile_identity_suci_t mobile_identity_suci;
    test_ue_t *test_ue = NULL;
    bson_t *doc = NULL;

    memset(&mobile_identity_suci, 0, sizeof(mobile_identity_suci));
    mobile_identity_suci.h.supi_format = OGS_NAS_5GS_SUPI_FORMAT_IMSI;
    mobile_identity_suci.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_SUCI;
    mobile_identity_suci.routing_indicator1 = 0;
    mobile_identity_suci.routing_indicator2 = 0xf;
    mobile_identity_suci.routing_indicator3 = 0xf;
    mobile_identity_suci.routing_indicator4 = 0xf;
    mobile_identity_suci.protection_scheme_id = OGS_PROTECTION_SCHEME_NULL;
    mobile_identity_suci.home_network_pki_value = 0;

    test_ue = test_ue_add_by_suci(&mobile_identity_suci, msin);
    ogs_assert(test_ue);

    test_ue->k_string = "465b5ce8b199b49faa5f0a2ee238a6bc";
    test_ue->opc_string = "e8ed289deba952e4283b54e88e6183ca";

    doc = new_doc(test_ue);
    ABTS_PTR_NOTNULL(tc, doc);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, doc));

    return test_ue;
}

static test_ue_t *ue_add(abts_case *tc, const char *msin)
{
    return ue_add_doc(tc, msin, test_db_new_non3gpp);
}

static void ue_remove(abts_case *tc, test_ue_t *test_ue)
{
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/* The TWAG's Create Session Request (test_swx_send() callback) */
static int twan_send_create_session_request(
        test_sess_t *sess, bool handover_ind)
{
    int rv, len;
    ogs_gtp2_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_gtp_xact_t *xact = NULL;
    test_bearer_t *bearer = NULL;
    uint8_t body[256];

    ogs_assert(sess);
    ogs_assert(!handover_ind);

    bearer = test_bearer_find_by_sess_ebi(sess, 5);
    if (!bearer)
        bearer = test_bearer_add(sess, 5);
    ogs_assert(bearer);

    len = test_twag_csr_payload(body, sizeof(body), sess->test_ue->imsi,
            sess->apn, test_echo_peer_recovery, sess->epdg_s2b_c_teid,
            bearer->enb_s1u_teid, TEST_TWAG_IPV4);

    pkbuf = ogs_pkbuf_alloc(NULL, OGS_TLV_MAX_HEADROOM + len);
    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_TLV_MAX_HEADROOM);
    ogs_pkbuf_put_data(pkbuf, body, len);

    memset(&h, 0, sizeof(ogs_gtp2_header_t));
    h.type = OGS_GTP2_CREATE_SESSION_REQUEST_TYPE;
    h.teid = 0;

    xact = ogs_gtp_xact_local_create(sess->gnode, &h, pkbuf, NULL, sess);
    ogs_assert(xact);

    rv = ogs_gtp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);

    return rv;
}

/* The TWAG's Delete Session Request: the Linked EBI alone */
static void twan_send_delete_session_request(test_sess_t *sess)
{
    int rv, len;
    ogs_gtp2_header_t h;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_gtp_xact_t *xact = NULL;
    uint8_t frame[64];

    len = strlen(TEST_TWAG_DSR_HEX) / 2;
    ogs_ascii_to_hex((char *)TEST_TWAG_DSR_HEX,
            strlen(TEST_TWAG_DSR_HEX), frame, sizeof(frame));

    pkbuf = ogs_pkbuf_alloc(NULL, OGS_TLV_MAX_HEADROOM + len);
    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_TLV_MAX_HEADROOM);
    ogs_pkbuf_put_data(pkbuf, frame + TEST_GTP2_HEADER_LEN,
            len - TEST_GTP2_HEADER_LEN);

    memset(&h, 0, sizeof(ogs_gtp2_header_t));
    h.type = OGS_GTP2_DELETE_SESSION_REQUEST_TYPE;
    h.teid = sess->smf_s2b_c_teid;

    xact = ogs_gtp_xact_local_create(sess->gnode, &h, pkbuf, NULL, sess);
    ogs_assert(xact);

    rv = ogs_gtp_xact_commit(xact);
    ogs_expect(rv == OGS_OK);
}

/*
 * The Create Session Response on S2a, as the TWAG reads it: the PGW S2a
 * GTP-C F-TEID (instance 1, type 36) at the top, the S2a-U PGW F-TEID
 * (instance 5, type 37) in the Bearer Context Created, and the Trusted
 * WLAN IPv4 Parameters of transparent single-connection mode.
 */
static void twan_recv_create_session_response(abts_case *tc,
        test_sess_t *sess, ogs_pkbuf_t *pkbuf)
{
    int rv, len, l = 0, bc_len = 0;
    uint8_t *ies = NULL, *v = NULL, *bc = NULL;
    uint8_t interface_type;
    uint32_t teid, ipv4, addr;
    ogs_gtp2_message_t gtp_message;
    ogs_gtp_xact_t *xact = NULL;
    test_bearer_t *bearer = NULL;
    ogs_paa_t paa;

    bearer = test_bearer_find_by_sess_ebi(sess, 5);
    ogs_assert(bearer);

    ABTS_TRUE(tc, pkbuf->len > TEST_GTP2_HEADER_LEN);
    ABTS_INT_EQUAL(tc, OGS_GTP2_CREATE_SESSION_RESPONSE_TYPE,
            ((uint8_t *)pkbuf->data)[1]);
    ies = (uint8_t *)pkbuf->data + TEST_GTP2_HEADER_LEN;
    len = pkbuf->len - TEST_GTP2_HEADER_LEN;

    /* To the TWAN's S2a GTP-C TEID */
    memcpy(&teid, (uint8_t *)pkbuf->data + 4, 4);
    ABTS_INT_EQUAL(tc, sess->epdg_s2b_c_teid, be32toh(teid));

    v = test_gtp2_ie_find(ies, len, OGS_GTP2_CAUSE_TYPE, 0, &l);
    ABTS_TRUE(tc, v && v[0] == OGS_GTP2_CAUSE_REQUEST_ACCEPTED);

    v = test_gtp2_ie_find(ies, len, OGS_GTP2_F_TEID_TYPE, 1, &l);
    ABTS_TRUE(tc, test_gtp2_f_teid_read(v, l, &interface_type, &teid, &ipv4));
    ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_PGW_GTP_C, interface_type);
    ABTS_TRUE(tc, teid != 0);
    ogs_assert(1 == inet_pton(AF_INET, TEST_SMF_GTPC_IPV4, &addr));
    ABTS_INT_EQUAL(tc, addr, ipv4);
    sess->smf_s2b_c_teid = teid;

    bc = test_gtp2_ie_find(ies, len, OGS_GTP2_BEARER_CONTEXT_TYPE, 0, &bc_len);
    ABTS_PTR_NOTNULL(tc, bc);
    if (bc) {
        v = test_gtp2_ie_find(bc, bc_len, OGS_GTP2_EBI_TYPE, 0, &l);
        ABTS_TRUE(tc, v && v[0] == 5);
        ABTS_PTR_EQUAL(tc, NULL, test_gtp2_ie_find(bc, bc_len,
                    OGS_GTP2_F_TEID_TYPE, 4, NULL));
        v = test_gtp2_ie_find(bc, bc_len, OGS_GTP2_F_TEID_TYPE, 5, &l);
        ABTS_TRUE(tc,
                test_gtp2_f_teid_read(v, l, &interface_type, &teid, &ipv4));
        ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_PGW_GTP_U, interface_type);
        ogs_assert(1 == inet_pton(AF_INET, TEST_UPF_GTPU_IPV4, &addr));
        ABTS_INT_EQUAL(tc, addr, ipv4);
        bearer->sgw_s1u_teid = teid;
        memset(&bearer->sgw_s1u_ip, 0, sizeof(bearer->sgw_s1u_ip));
        bearer->sgw_s1u_ip.ipv4 = 1;
        bearer->sgw_s1u_ip.addr = ipv4;
        bearer->sgw_s1u_ip.len = OGS_IPV4_LEN;
    }

    v = test_gtp2_ie_find(ies, len, OGS_GTP2_IP4CP_TYPE, 0, &l);
    ABTS_TRUE(tc, v && l == OGS_IPV4_LEN + 1);
    if (v && l == OGS_IPV4_LEN + 1) {
        ABTS_INT_EQUAL(tc, TEST_SESSION_PREFIXLEN, v[0]);
        ogs_assert(1 == inet_pton(AF_INET, TEST_SESSION_GATEWAY, &addr));
        ABTS_TRUE(tc, memcmp(v + 1, &addr, OGS_IPV4_LEN) == 0);
    }

    /* The TWAG's APN-AMBR 0/0 is replaced by the PCRF's (Gx CCA) */
    v = test_gtp2_ie_find(ies, len, OGS_GTP2_AMBR_TYPE, 0, &l);
    ABTS_TRUE(tc, v && l == 8);
    if (v && l == 8) {
        ABTS_TRUE(tc, v[0] | v[1] | v[2] | v[3]);
        ABTS_TRUE(tc, v[4] | v[5] | v[6] | v[7]);
    }

    v = test_gtp2_ie_find(ies, len, OGS_GTP2_PAA_TYPE, 0, &l);
    ABTS_TRUE(tc, v && l == OGS_PAA_IPV4_LEN);
    if (v && l == OGS_PAA_IPV4_LEN) {
        memset(&paa, 0, sizeof(paa));
        memcpy(&paa, v, l);
        ABTS_INT_EQUAL(tc, OGS_PDU_SESSION_TYPE_IPV4, paa.session_type);
        sess->ue_ip.ipv4 = 1;
        sess->ue_ip.addr = paa.addr;
    }

    /* Close the transaction */
    rv = ogs_gtp2_parse_msg(&gtp_message, pkbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);
    if (rv == OGS_OK) {
        rv = ogs_gtp_xact_receive(sess->gnode, &gtp_message.h, &xact);
        ABTS_INT_EQUAL(tc, OGS_OK, rv);
        if (rv == OGS_OK)
            ogs_expect(OGS_OK == ogs_gtp_xact_commit(xact));
    }
    ogs_pkbuf_free(pkbuf);
}

/* WLAN attach through the TWAN: SWx, then the TWAG's Create Session */
static test_sess_t *twan_attach_apn(abts_case *tc, test_ue_t *test_ue,
        peer_t *twan, char *apn)
{
    test_sess_t *sess = NULL;
    ogs_pkbuf_t *recvbuf = NULL;

    sess = test_sess_add_by_apn(test_ue, apn, OGS_GTP2_RAT_TYPE_WLAN);
    ogs_assert(sess);
    OGS_SETUP_GTP_NODE(sess, twan->gnode);

    test_swx_send(sess, false, twan_send_create_session_request);

    recvbuf = test_epdg_read_timeout(twan->c, 5000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf)
        twan_recv_create_session_response(tc, sess, recvbuf);

    ABTS_TRUE(tc, sess->smf_s2b_c_teid != 0);
    ABTS_TRUE(tc, sess->ue_ip.ipv4);

    return sess;
}

static test_sess_t *twan_attach(abts_case *tc, test_ue_t *test_ue,
        peer_t *twan)
{
    return twan_attach_apn(tc, test_ue, twan, (char *)"internet");
}

/* WLAN attach through the ePDG, same APN as the TWAN's */
static test_sess_t *epdg_attach(abts_case *tc, test_ue_t *test_ue,
        peer_t *epdg)
{
    test_sess_t *sess = NULL;
    ogs_pkbuf_t *recvbuf = NULL;

    sess = test_sess_add_by_apn(test_ue, "internet", OGS_GTP2_RAT_TYPE_WLAN);
    ogs_assert(sess);
    OGS_SETUP_GTP_NODE(sess, epdg->gnode);

    test_swx_send(sess, false, test_s2b_send_create_session_request);

    recvbuf = test_epdg_read_timeout(epdg->c, 5000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf)
        test_s2b_recv(sess, recvbuf);

    ABTS_TRUE(tc, sess->smf_s2b_c_teid != 0);
    ABTS_TRUE(tc, sess->ue_ip.ipv4);

    return sess;
}

/* Uplink to the UPF, downlink back on the peer's own GTP-U TEID */
static void ping(abts_case *tc, peer_t *peer, test_sess_t *sess)
{
    test_bearer_t *bearer = test_bearer_find_by_sess_ebi(sess, 5);
    ogs_pkbuf_t *recvbuf = NULL;
    uint32_t teid;

    ogs_assert(bearer);
    ABTS_INT_EQUAL(tc, OGS_OK,
            test_gtpu_send_ping(peer->u, bearer, TEST_PING_IPV4));
    recvbuf = test_epdg_read_timeout(peer->u, 3000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf) {
        ABTS_TRUE(tc, recvbuf->len > 8);
        memcpy(&teid, (uint8_t *)recvbuf->data + 4, 4);
        ABTS_INT_EQUAL(tc, bearer->enb_s1u_teid, be32toh(teid));
        ogs_pkbuf_free(recvbuf);
    }
}

static void detach(abts_case *tc, peer_t *peer, test_sess_t *sess, bool twan)
{
    ogs_pkbuf_t *recvbuf = NULL;

    if (twan)
        twan_send_delete_session_request(sess);
    else
        ABTS_INT_EQUAL(tc, OGS_OK, test_s2b_send_delete_session_request(sess));
    recvbuf = test_epdg_read_timeout(peer->c, 5000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf)
        test_s2b_recv(sess, recvbuf);
}

/* Session-Id of the last S6b AAR */
static void last_aar_sid(char *sid, size_t len)
{
    test_s6b_event_t events[TEST_S6B_MAX_EVENTS];
    int i, n = test_s6b_events_get(events, TEST_S6B_MAX_EVENTS);

    sid[0] = '\0';
    for (i = n - 1; i >= 0; i--) {
        if (events[i].type == 'A') {
            ogs_cpystrn(sid, events[i].sid, len);
            return;
        }
    }
}

/* Position of the S6b request type/sid, -1 if none */
static int s6b_event_index(char type, const char *sid)
{
    test_s6b_event_t events[TEST_S6B_MAX_EVENTS];
    int i, n = test_s6b_events_get(events, TEST_S6B_MAX_EVENTS);

    for (i = 0; i < n; i++)
        if (events[i].type == type && !strcmp(events[i].sid, sid))
            return i;
    return -1;
}

/*
 * Nothing but Echo Requests on the GTP-C of a and b (NULL: none) for
 * timeout_ms, or until the STR of sid (NULL: none) arrives
 */
static int wait_str(abts_case *tc, peer_t *a, peer_t *b, const char *sid,
        int timeout_ms)
{
    ogs_time_t deadline = ogs_get_monotonic_time() +
        ogs_time_from_msec(timeout_ms);
    ogs_pkbuf_t *recvbuf = NULL;

    while (ogs_get_monotonic_time() < deadline) {
        if (sid) {
            int index = s6b_event_index('S', sid);
            if (index >= 0)
                return index;
        }

        recvbuf = test_epdg_read_timeout(a->c, 100);
        ABTS_PTR_EQUAL(tc, NULL, recvbuf);
        if (recvbuf)
            ogs_pkbuf_free(recvbuf);
        if (b) {
            recvbuf = test_epdg_read_timeout(b->c, 100);
            ABTS_PTR_EQUAL(tc, NULL, recvbuf);
            if (recvbuf)
                ogs_pkbuf_free(recvbuf);
        }
    }

    return -1;
}

/*
 * The TWAG's attach: the Create Session Response IEs, the user plane
 * through the TWAN's F-TEID, S6b as on S2b, and the TWAG's Delete Session.
 */
static void test1_func(abts_case *tc, void *data)
{
    peer_t twan;
    test_ue_t *test_ue = NULL;
    test_sess_t *sess = NULL;
    char sid[128];

    peer_open(&twan, true);
    test_ue = ue_add(tc, "1032548691");
    test_s6b_events_reset();

    sess = twan_attach(tc, test_ue, &twan);
    last_aar_sid(sid, sizeof(sid));
    ABTS_TRUE(tc, sid[0] != '\0');
    ping(tc, &twan, sess);

    detach(tc, &twan, sess, true);
    ABTS_TRUE(tc, wait_str(tc, &twan, NULL, sid, 5000) >= 0);
    ABTS_INT_EQUAL(tc, 1, test_s6b_events_count('A'));
    ABTS_INT_EQUAL(tc, 1, test_s6b_events_count('S'));

    ue_remove(tc, test_ue);
    peer_close(&twan);
}

/*
 * One UE, one APN, an S2b session through the ePDG and an S2a session
 * through the TWAN: neither replaces the other, though smf.s2b and
 * smf.s2a both replace across peers. data != NULL: the TWAN first.
 */
static void test2_func(abts_case *tc, void *data)
{
    bool twan_first = data != NULL;
    peer_t epdg, twan;
    test_ue_t *test_ue = NULL;
    test_sess_t *s2b_sess = NULL, *s2a_sess = NULL;
    char s2b_sid[128], s2a_sid[128];

    peer_open(&epdg, false);
    peer_open(&twan, true);
    test_ue = ue_add(tc, "1032548691");
    test_s6b_events_reset();

    if (twan_first) {
        s2a_sess = twan_attach(tc, test_ue, &twan);
        last_aar_sid(s2a_sid, sizeof(s2a_sid));
        s2b_sess = epdg_attach(tc, test_ue, &epdg);
        last_aar_sid(s2b_sid, sizeof(s2b_sid));
    } else {
        s2b_sess = epdg_attach(tc, test_ue, &epdg);
        last_aar_sid(s2b_sid, sizeof(s2b_sid));
        s2a_sess = twan_attach(tc, test_ue, &twan);
        last_aar_sid(s2a_sid, sizeof(s2a_sid));
    }
    ABTS_TRUE(tc, strcmp(s2b_sid, s2a_sid) != 0);
    ABTS_TRUE(tc, s2b_sess->ue_ip.addr != s2a_sess->ue_ip.addr);

    /* Both stay */
    ABTS_INT_EQUAL(tc, -1, wait_str(tc, &epdg, &twan, NULL, 1500));
    ABTS_INT_EQUAL(tc, 0, test_s6b_events_count('S'));
    ping(tc, &epdg, s2b_sess);
    ping(tc, &twan, s2a_sess);

    /* The TWAN's detach releases its session alone */
    detach(tc, &twan, s2a_sess, true);
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, s2a_sid, 5000) >= 0);
    ABTS_INT_EQUAL(tc, -1, s6b_event_index('S', s2b_sid));
    ping(tc, &epdg, s2b_sess);

    detach(tc, &epdg, s2b_sess, false);
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, s2b_sid, 5000) >= 0);

    ue_remove(tc, test_ue);
    peer_close(&twan);
    peer_close(&epdg);
}

/*
 * The TWAN restarts (a new Restart Counter in another UE's Create
 * Session Request): its old sessions are released, the ePDG's stay.
 */
static void test3_func(abts_case *tc, void *data)
{
    peer_t epdg, twan;
    test_ue_t *test_ue1 = NULL, *test_ue2 = NULL, *test_ue3 = NULL;
    test_sess_t *sess2 = NULL, *sess3 = NULL;
    char sid1[128], sid2[128], sid3[128];

    peer_open(&epdg, false);
    peer_open(&twan, true);
    test_ue1 = ue_add(tc, "1032548691");
    test_ue2 = ue_add(tc, "1032548692");
    test_ue3 = ue_add(tc, "1032548693");
    test_s6b_events_reset();

    twan_attach(tc, test_ue1, &twan);
    last_aar_sid(sid1, sizeof(sid1));
    sess2 = epdg_attach(tc, test_ue2, &epdg);
    last_aar_sid(sid2, sizeof(sid2));

    test_echo_peer_recovery++;
    sess3 = twan_attach(tc, test_ue3, &twan);
    last_aar_sid(sid3, sizeof(sid3));
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, sid1, 5000) >= 0);
    ABTS_INT_EQUAL(tc, -1, wait_str(tc, &epdg, &twan, NULL, 500));
    ABTS_INT_EQUAL(tc, -1, s6b_event_index('S', sid2));
    ABTS_INT_EQUAL(tc, -1, s6b_event_index('S', sid3));

    ping(tc, &epdg, sess2);
    ping(tc, &twan, sess3);

    detach(tc, &twan, sess3, true);
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, sid3, 5000) >= 0);
    detach(tc, &epdg, sess2, false);
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, sid2, 5000) >= 0);

    ue_remove(tc, test_ue3);
    ue_remove(tc, test_ue2);
    ue_remove(tc, test_ue1);
    peer_close(&twan);
    peer_close(&epdg);
}

/*
 * The TWAN stops answering Echo Requests: after N3 tries and the hold
 * time its sessions are released locally; the ePDG's stay.
 */
static void test4_func(abts_case *tc, void *data)
{
    peer_t epdg, twan;
    test_ue_t *test_ue1 = NULL, *test_ue2 = NULL;
    test_sess_t *sess2 = NULL;
    char sid1[128], sid2[128];
    int echo_requests;

    peer_open(&epdg, false);
    peer_open(&twan, true);
    test_ue1 = ue_add(tc, "1032548691");
    test_ue2 = ue_add(tc, "1032548692");
    test_s6b_events_reset();

    twan_attach(tc, test_ue1, &twan);
    last_aar_sid(sid1, sizeof(sid1));
    sess2 = epdg_attach(tc, test_ue2, &epdg);
    last_aar_sid(sid2, sizeof(sid2));

    /* Path management towards the TWAN runs and is answered */
    echo_requests = test_epdg_echo_requests;
    ABTS_INT_EQUAL(tc, -1, wait_str(tc, &epdg, &twan, NULL, 2500));
    ABTS_TRUE(tc, test_epdg_echo_requests > echo_requests);
    ABTS_INT_EQUAL(tc, 0, test_s6b_events_count('S'));

    test_echo_peer_answer = false;
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, sid1, 40000) >= 0);
    test_echo_peer_answer = true;
    ABTS_INT_EQUAL(tc, -1, s6b_event_index('S', sid2));

    ping(tc, &epdg, sess2);
    detach(tc, &epdg, sess2, false);
    ABTS_TRUE(tc, wait_str(tc, &epdg, &twan, sid2, 5000) >= 0);

    ue_remove(tc, test_ue2);
    ue_remove(tc, test_ue1);
    peer_close(&twan);
    peer_close(&epdg);
}

/*
 * A bearer request to the TWAN: its type, the TWAN's S2a GTP-C TEID and
 * the Linked EBI; the TWAG answers neither (it is left unanswered here).
 */
static void check_bearer_request(abts_case *tc, test_sess_t *sess,
        ogs_pkbuf_t *pkbuf, uint8_t type)
{
    uint8_t *ies = (uint8_t *)pkbuf->data + TEST_GTP2_HEADER_LEN;
    int len = pkbuf->len - TEST_GTP2_HEADER_LEN;
    uint8_t *v = NULL;
    uint32_t teid;
    int l = 0;

    ABTS_TRUE(tc, len > 0);
    ABTS_INT_EQUAL(tc, type, ((uint8_t *)pkbuf->data)[1]);
    memcpy(&teid, (uint8_t *)pkbuf->data + 4, 4);
    ABTS_INT_EQUAL(tc, sess->epdg_s2b_c_teid, be32toh(teid));

    v = test_gtp2_ie_find(ies, len, OGS_GTP2_EBI_TYPE, 0, &l);
    ABTS_TRUE(tc, v && l == 1 && v[0] == 5);
}

/*
 * The SMF releases the PDN connection (a GTP-U Error Indication from the
 * TWAN on the default bearer, TS 23.007) with a Delete Bearer Request,
 * Linked EBI 5, that the TWAN never answers: the session is released
 * locally (PFCP, Gx, S6b STR) after the GTP-C retries.
 */
static void test5_func(abts_case *tc, void *data)
{
    peer_t twan;
    test_ue_t *test_ue = NULL;
    test_sess_t *sess = NULL;
    test_bearer_t *bearer = NULL;
    ogs_pkbuf_t *recvbuf = NULL;
    ogs_time_t deadline;
    char sid[128];
    int requests = 0;

    peer_open(&twan, true);
    test_ue = ue_add(tc, "1032548691");
    test_s6b_events_reset();

    sess = twan_attach(tc, test_ue, &twan);
    last_aar_sid(sid, sizeof(sid));
    ping(tc, &twan, sess);

    bearer = test_bearer_find_by_sess_ebi(sess, 5);
    ogs_assert(bearer);
    ABTS_INT_EQUAL(tc, OGS_OK,
            test_gtpu_send_error_indication(twan.u, bearer));

    deadline = ogs_get_monotonic_time() + ogs_time_from_sec(40);
    while (ogs_get_monotonic_time() < deadline &&
            s6b_event_index('S', sid) < 0) {
        recvbuf = test_epdg_read_timeout(twan.c, 200);
        if (!recvbuf)
            continue;
        check_bearer_request(tc, sess, recvbuf,
                OGS_GTP2_DELETE_BEARER_REQUEST_TYPE);
        requests++;
        ogs_pkbuf_free(recvbuf);
    }
    ABTS_TRUE(tc, s6b_event_index('S', sid) >= 0);
    ABTS_TRUE(tc, requests >= 1);

    /* No user plane left: the UPF answers the old TEID with an Error
     * Indication, never with the ping's reply */
    ABTS_INT_EQUAL(tc, OGS_OK,
            test_gtpu_send_ping(twan.u, bearer, TEST_PING_IPV4));
    recvbuf = test_epdg_read_timeout(twan.u, 1000);
    if (recvbuf) {
        ABTS_INT_EQUAL(tc, OGS_GTPU_MSGTYPE_ERR_IND,
                ((uint8_t *)recvbuf->data)[1]);
        ogs_pkbuf_free(recvbuf);
    }

    ue_remove(tc, test_ue);
    peer_close(&twan);
}

/*
 * A dedicated bearer from a PCC rule (test_db_new_session(), APN ims): the
 * Create Bearer Request carries the S2a-U PGW F-TEID at instance 5 (type
 * 37). The TWAN never answers it: after the GTP-C retries the SMF removes
 * the bearer from the UPF ("No Create Bearer Response") and the PDN
 * connection stays on its default bearer.
 */
static void test6_func(abts_case *tc, void *data)
{
    peer_t twan;
    test_ue_t *test_ue = NULL;
    test_sess_t *sess = NULL;
    ogs_pkbuf_t *recvbuf = NULL;
    ogs_time_t deadline;
    uint8_t *bc = NULL, *v = NULL, interface_type;
    uint32_t teid, ipv4;
    char sid[128];
    int bc_len = 0, l = 0, requests = 0;

    peer_open(&twan, true);
    test_ue = ue_add_doc(tc, "1032548691", test_db_new_session);
    test_s6b_events_reset();

    sess = twan_attach_apn(tc, test_ue, &twan, (char *)"ims");
    last_aar_sid(sid, sizeof(sid));

    recvbuf = test_epdg_read_timeout(twan.c, 5000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf) {
        check_bearer_request(tc, sess, recvbuf,
                OGS_GTP2_CREATE_BEARER_REQUEST_TYPE);
        bc = test_gtp2_ie_find(
                (uint8_t *)recvbuf->data + TEST_GTP2_HEADER_LEN,
                recvbuf->len - TEST_GTP2_HEADER_LEN,
                OGS_GTP2_BEARER_CONTEXT_TYPE, 0, &bc_len);
        ABTS_PTR_NOTNULL(tc, bc);
        if (bc) {
            v = test_gtp2_ie_find(bc, bc_len, OGS_GTP2_F_TEID_TYPE, 5, &l);
            ABTS_TRUE(tc, test_gtp2_f_teid_read(
                        v, l, &interface_type, &teid, &ipv4));
            ABTS_INT_EQUAL(tc, OGS_GTP2_F_TEID_S2A_PGW_GTP_U, interface_type);
            ABTS_PTR_EQUAL(tc, NULL, test_gtp2_ie_find(bc, bc_len,
                        OGS_GTP2_F_TEID_TYPE, 1, NULL));
            ABTS_PTR_NOTNULL(tc, test_gtp2_ie_find(bc, bc_len,
                        OGS_GTP2_BEARER_TFT_TYPE, 0, NULL));
        }
        requests++;
        ogs_pkbuf_free(recvbuf);
    }

    /* Retransmissions of that request only, until the SMF gives up */
    deadline = ogs_get_monotonic_time() + ogs_time_from_sec(40);
    while (ogs_get_monotonic_time() < deadline) {
        recvbuf = test_epdg_read_timeout(twan.c, 6000);
        if (!recvbuf)
            break;
        check_bearer_request(tc, sess, recvbuf,
                OGS_GTP2_CREATE_BEARER_REQUEST_TYPE);
        requests++;
        ogs_pkbuf_free(recvbuf);
    }
    ABTS_TRUE(tc, ogs_get_monotonic_time() < deadline);
    ABTS_TRUE(tc, requests > 1);

    /* The PDN connection is still up */
    ABTS_INT_EQUAL(tc, 0, test_s6b_events_count('S'));
    ping(tc, &twan, sess);

    detach(tc, &twan, sess, true);
    ABTS_TRUE(tc, wait_str(tc, &twan, NULL, sid, 5000) >= 0);

    ue_remove(tc, test_ue);
    peer_close(&twan);
}

abts_suite *test_s2a(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test2_func, (void *)"twan first");
    abts_run_test(suite, test3_func, NULL);
    abts_run_test(suite, test4_func, NULL);
    abts_run_test(suite, test5_func, NULL);
    abts_run_test(suite, test6_func, NULL);

    return suite;
}
