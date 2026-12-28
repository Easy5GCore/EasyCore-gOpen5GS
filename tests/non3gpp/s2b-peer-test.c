/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * smf.s2b (src/smf/s2b-peer.c) with two ePDG nodes. Runs with
 * configs/non3gpp-s2b.yaml: replace_cross_peer, peer_restart_cleanup,
 * path_failure_hold 2 s, echo_interval 1 s.
 *
 * The test AAA records the S6b AAR/STR order. The SMF sends the Gx CCR-I
 * of a new session after its S6b AAR, and the Gx CCR-T of the session it
 * replaces together with that session's S6b STR, so "STR(old) after
 * AAR(new) and the new session works" checks the order the PCRF sees.
 */

#include "test-common.h"
#include "test-fd-path.h"
#include "gtp-path.h"
#include "s2b-build.h"

#define TEST_EPDG2_IPV4         "127.0.0.50"

typedef struct epdg_s {
    ogs_socknode_t *c;
    ogs_socknode_t *u;
    ogs_gtp_node_t *gnode;      /* towards the SMF */
} epdg_t;

static ogs_list_t epdg2_gnode_list;

static void epdg_open(epdg_t *epdg, const char *ipv4)
{
    ogs_gtp_node_t *smf = ogs_list_first(&test_self()->gtpc_list);

    ogs_assert(smf);
    memset(epdg, 0, sizeof(*epdg));

    if (ipv4) {
        epdg->c = test_epdg_server_addr(ipv4, OGS_GTPV2_C_UDP_PORT);
        epdg->u = test_epdg_server_addr(ipv4, OGS_GTPV1_U_UDP_PORT);
        ogs_list_init(&epdg2_gnode_list);
        epdg->gnode = ogs_gtp_node_add_by_addr(&epdg2_gnode_list, &smf->addr);
    } else {
        epdg->c = test_epdg_server(OGS_GTPV2_C_UDP_PORT);
        epdg->u = test_epdg_server(OGS_GTPV1_U_UDP_PORT);
        epdg->gnode = smf;
    }
    ogs_assert(epdg->c);
    ogs_assert(epdg->u);
    ogs_assert(epdg->gnode);
    ogs_assert(OGS_OK == ogs_gtp_connect(epdg->c->sock, NULL, epdg->gnode));
}

static void epdg_close(epdg_t *epdg)
{
    test_epdg_close(epdg->c);
    test_epdg_close(epdg->u);
    if (epdg->gnode != ogs_list_first(&test_self()->gtpc_list))
        ogs_gtp_node_remove_all(&epdg2_gnode_list);
}

static test_ue_t *ue_add(abts_case *tc, const char *msin)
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

    doc = test_db_new_non3gpp(test_ue);
    ABTS_PTR_NOTNULL(tc, doc);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, doc));

    return test_ue;
}

static void ue_remove(abts_case *tc, test_ue_t *test_ue)
{
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/* WLAN attach through epdg: SWx, then S2b Create Session */
static test_sess_t *attach(abts_case *tc, test_ue_t *test_ue, epdg_t *epdg,
        uint32_t requested_ipv4)
{
    test_sess_t *sess = NULL;
    ogs_pkbuf_t *recvbuf = NULL;

    sess = test_sess_add_by_apn(test_ue, "wlan", OGS_GTP2_RAT_TYPE_WLAN);
    ogs_assert(sess);
    OGS_SETUP_GTP_NODE(sess, epdg->gnode);

    test_s2b_requested_ipv4 = requested_ipv4;
    test_swx_send(sess, false, test_s2b_send_create_session_request);

    recvbuf = test_epdg_read_timeout(epdg->c, 5000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf)
        test_s2b_recv(sess, recvbuf);
    test_s2b_requested_ipv4 = 0;

    ABTS_TRUE(tc, sess->smf_s2b_c_teid != 0);
    ABTS_TRUE(tc, sess->ue_ip.ipv4);

    return sess;
}

static void ping(abts_case *tc, epdg_t *epdg, test_sess_t *sess)
{
    test_bearer_t *bearer = test_bearer_find_by_sess_ebi(sess, 5);
    ogs_pkbuf_t *recvbuf = NULL;

    ogs_assert(bearer);
    ABTS_INT_EQUAL(tc, OGS_OK,
            test_gtpu_send_ping(epdg->u, bearer, TEST_PING_IPV4));
    recvbuf = test_epdg_read_timeout(epdg->u, 3000);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (recvbuf)
        ogs_pkbuf_free(recvbuf);
}

static void detach(abts_case *tc, epdg_t *epdg, test_sess_t *sess)
{
    ogs_pkbuf_t *recvbuf = NULL;

    ABTS_INT_EQUAL(tc, OGS_OK, test_s2b_send_delete_session_request(sess));
    recvbuf = test_epdg_read_timeout(epdg->c, 5000);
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
 * Wait for the STR of sid while reading epdg's GTP-C socket: nothing but
 * Echo Requests may arrive there (the SMF says nothing on S2b).
 */
static int wait_str(abts_case *tc, epdg_t *epdg, const char *sid,
        int timeout_ms)
{
    ogs_time_t deadline = ogs_get_monotonic_time() +
        ogs_time_from_msec(timeout_ms);
    ogs_pkbuf_t *recvbuf = NULL;

    while (ogs_get_monotonic_time() < deadline) {
        int index = s6b_event_index('S', sid);
        if (index >= 0)
            return index;

        recvbuf = test_epdg_read_timeout(epdg->c, 200);
        ABTS_PTR_EQUAL(tc, NULL, recvbuf);
        if (recvbuf)
            ogs_pkbuf_free(recvbuf);
    }

    return -1;
}

/* Nothing on epdg (GTP-C, GTP-U) for timeout_ms, Echo Requests apart */
static void expect_silence(abts_case *tc, epdg_t *epdg, int timeout_ms)
{
    ogs_pkbuf_t *recvbuf = NULL;

    recvbuf = test_epdg_read_timeout(epdg->c, timeout_ms);
    ABTS_PTR_EQUAL(tc, NULL, recvbuf);
    if (recvbuf)
        ogs_pkbuf_free(recvbuf);

    recvbuf = test_epdg_read_timeout(epdg->u, 100);
    ABTS_PTR_EQUAL(tc, NULL, recvbuf);
    if (recvbuf)
        ogs_pkbuf_free(recvbuf);
}

/*
 * Cross-peer replace: the phone attaches again through another ePDG while
 * its first session still exists, with the same UE address (data != NULL)
 * or a new one.
 */
static void test1_func(abts_case *tc, void *data)
{
    bool same_address = data != NULL;
    epdg_t epdg1, epdg2;
    test_ue_t *test_ue = NULL;
    test_sess_t *old_sess = NULL, *new_sess = NULL;
    char old_sid[128], new_sid[128];
    int new_aar, old_str;

    epdg_open(&epdg1, NULL);
    epdg_open(&epdg2, TEST_EPDG2_IPV4);
    test_ue = ue_add(tc, "1032548691");
    test_s6b_events_reset();

    old_sess = attach(tc, test_ue, &epdg1, 0);
    last_aar_sid(old_sid, sizeof(old_sid));
    ABTS_TRUE(tc, old_sid[0] != '\0');
    ping(tc, &epdg1, old_sess);

    /* Same UE, same APN, through the second ePDG */
    new_sess = attach(tc, test_ue, &epdg2,
            same_address ? old_sess->ue_ip.addr : 0);
    if (same_address)
        ABTS_INT_EQUAL(tc, old_sess->ue_ip.addr, new_sess->ue_ip.addr);
    else
        ABTS_TRUE(tc, old_sess->ue_ip.addr != new_sess->ue_ip.addr);
    last_aar_sid(new_sid, sizeof(new_sid));
    ABTS_TRUE(tc, strcmp(old_sid, new_sid) != 0);

    /* The old session is released after the new one's authorization,
     * locally: nothing to the first ePDG */
    old_str = wait_str(tc, &epdg1, old_sid, 5000);
    ABTS_TRUE(tc, old_str >= 0);
    new_aar = s6b_event_index('A', new_sid);
    ABTS_TRUE(tc, new_aar >= 0);
    ABTS_TRUE(tc, new_aar < old_str);
    ABTS_INT_EQUAL(tc, -1, s6b_event_index('S', new_sid));
    expect_silence(tc, &epdg1, 500);

    /* The new session's user plane survived the old session's deletion */
    ping(tc, &epdg2, new_sess);
    expect_silence(tc, &epdg1, 100);

    detach(tc, &epdg2, new_sess);
    ABTS_TRUE(tc, wait_str(tc, &epdg2, new_sid, 5000) >= 0);
    expect_silence(tc, &epdg1, 300);

    ue_remove(tc, test_ue);
    epdg_close(&epdg2);
    epdg_close(&epdg1);
}

/*
 * Path failure: the ePDG stops answering Echo Requests; after N3 tries
 * and the hold time, its sessions are released locally.
 */
static void test2_func(abts_case *tc, void *data)
{
    epdg_t epdg1;
    test_ue_t *test_ue = NULL;
    test_sess_t *sess = NULL;
    char sid[128];
    ogs_time_t start;
    int echo_requests;

    epdg_open(&epdg1, NULL);
    test_ue = ue_add(tc, "1032548691");
    test_s6b_events_reset();

    sess = attach(tc, test_ue, &epdg1, 0);
    last_aar_sid(sid, sizeof(sid));
    ping(tc, &epdg1, sess);

    /* Path management is running and answered: the session stays */
    echo_requests = test_epdg_echo_requests;
    expect_silence(tc, &epdg1, 2500);
    ABTS_TRUE(tc, test_epdg_echo_requests > echo_requests);
    ABTS_INT_EQUAL(tc, 0, test_s6b_events_count('S'));

    /* Path failure: T3 x (N3 + 1) = 10 s with the default timers, then
     * the 2 s hold */
    test_epdg_echo_answer = false;
    start = ogs_get_monotonic_time();
    ABTS_TRUE(tc, wait_str(tc, &epdg1, sid, 40000) >= 0);
    ABTS_TRUE(tc, ogs_get_monotonic_time() - start >= ogs_time_from_sec(2));
    test_epdg_echo_answer = true;
    expect_silence(tc, &epdg1, 500);

    ue_remove(tc, test_ue);
    epdg_close(&epdg1);
}

/*
 * Peer restart: a new Restart Counter from the ePDG releases the sessions
 * of its previous incarnation, without any S2b signalling.
 */
static void test3_func(abts_case *tc, void *data)
{
    epdg_t epdg1;
    test_ue_t *test_ue1 = NULL, *test_ue2 = NULL;
    test_sess_t *sess1 = NULL, *sess2 = NULL;
    char sid1[128], sid2[128];

    epdg_open(&epdg1, NULL);
    test_ue1 = ue_add(tc, "1032548691");
    test_ue2 = ue_add(tc, "1032548692");
    test_s6b_events_reset();

    sess1 = attach(tc, test_ue1, &epdg1, 0);
    ABTS_PTR_NOTNULL(tc, sess1);
    last_aar_sid(sid1, sizeof(sid1));

    /* The ePDG restarted; its first message is another UE's attach */
    test_epdg_recovery++;
    sess2 = attach(tc, test_ue2, &epdg1, 0);
    last_aar_sid(sid2, sizeof(sid2));
    ABTS_TRUE(tc, wait_str(tc, &epdg1, sid1, 5000) >= 0);
    ABTS_INT_EQUAL(tc, -1, s6b_event_index('S', sid2));
    expect_silence(tc, &epdg1, 500);

    ping(tc, &epdg1, sess2);
    detach(tc, &epdg1, sess2);
    ABTS_TRUE(tc, wait_str(tc, &epdg1, sid2, 5000) >= 0);

    ue_remove(tc, test_ue2);
    ue_remove(tc, test_ue1);
    epdg_close(&epdg1);
}

/*
 * Peer restart revealed by the attach of a UE that still has a session
 * from the previous incarnation: that session is replaced (released
 * after the new session's authorization), not dropped first.
 */
static void test4_func(abts_case *tc, void *data)
{
    epdg_t epdg1;
    test_ue_t *test_ue = NULL;
    test_sess_t *old_sess = NULL, *new_sess = NULL;
    char old_sid[128], new_sid[128];
    int new_aar, old_str;

    epdg_open(&epdg1, NULL);
    test_ue = ue_add(tc, "1032548691");
    test_s6b_events_reset();

    old_sess = attach(tc, test_ue, &epdg1, 0);
    last_aar_sid(old_sid, sizeof(old_sid));

    test_epdg_recovery++;
    new_sess = attach(tc, test_ue, &epdg1, old_sess->ue_ip.addr);
    ABTS_INT_EQUAL(tc, old_sess->ue_ip.addr, new_sess->ue_ip.addr);
    last_aar_sid(new_sid, sizeof(new_sid));

    old_str = wait_str(tc, &epdg1, old_sid, 5000);
    ABTS_TRUE(tc, old_str >= 0);
    new_aar = s6b_event_index('A', new_sid);
    ABTS_TRUE(tc, new_aar >= 0);
    ABTS_TRUE(tc, new_aar < old_str);
    expect_silence(tc, &epdg1, 500);

    ping(tc, &epdg1, new_sess);
    detach(tc, &epdg1, new_sess);
    ABTS_TRUE(tc, wait_str(tc, &epdg1, new_sid, 5000) >= 0);

    ue_remove(tc, test_ue);
    epdg_close(&epdg1);
}

abts_suite *test_s2b_peer(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, (void *)"same address");
    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test3_func, NULL);
    abts_run_test(suite, test4_func, NULL);

    return suite;
}
