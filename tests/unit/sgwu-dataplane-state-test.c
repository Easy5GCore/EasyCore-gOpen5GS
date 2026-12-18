/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "sgwu/context.h"
#include "sgwu/dataplane/state.h"
#include "core/abts.h"

abts_suite *test_sgwu_dataplane_state(abts_suite *suite);

static size_t compiled(const ogs_sock_t *sock)
{
    sgwu_dp_state_t *state = sgwu_dp_state_build(sock);
    size_t count;

    ogs_assert(state);
    count = state->count;
    sgwu_dp_state_free(state);
    return count;
}

static void set_peer(ogs_gtp_node_t *node, ogs_pfcp_far_t *far,
        ogs_sock_t *sock, const char *address, uint32_t teid)
{
    node->sock = sock;
    node->addr.ogs_sa_family = AF_INET;
    node->addr.sin.sin_port = htobe16(OGS_GTPV1_U_UDP_PORT);
    ogs_assert(inet_pton(AF_INET, address, &node->addr.sin.sin_addr) == 1);
    far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    far->outer_header_creation.gtpu4 = 1;
    far->outer_header_creation.teid = teid;
    far->outer_header_creation.addr = node->addr.sin.sin_addr.s_addr;
    far->gnode = node;
}

static void set_tunnel(ogs_pfcp_pdr_t *pdr, sgwu_sess_t *sess,
        ogs_pfcp_interface_t src_if, uint32_t teid, ogs_pfcp_far_t *far)
{
    pdr->sess = &sess->pfcp;
    pdr->src_if = src_if;
    pdr->far = far;
    pdr->f_teid_len = 9;
    pdr->f_teid.ipv4 = 1;
    pdr->f_teid.teid = teid;
    pdr->outer_header_removal_len = 1;
    pdr->outer_header_removal.description =
        OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
    ogs_list_add(&sess->pfcp.pdr_list, pdr);
}

/* SGW-C installs one relay per direction for each EPS bearer. */
static void test_bearer_relays(abts_case *tc, void *data)
{
    enum { UL, DL, PDR_COUNT };
    sgwu_sess_t sess = {0};
    ogs_pfcp_pdr_t pdr[PDR_COUNT] = {0};
    ogs_pfcp_far_t s5 = {0}, s1 = {0};
    ogs_pfcp_qer_t qer = {.id = 1};
    ogs_pfcp_urr_t urr = {.id = 1};
    ogs_pfcp_rule_t rule = {0};
    ogs_gtp_node_t pgw = {0}, enb = {0};
    ogs_sock_t sock = {.family = AF_INET, .fd = 7};
    ogs_sock_t other = {.family = AF_INET, .fd = 8};
    ogs_pkbuf_t *buffered = NULL;
    sgwu_dp_state_t *state;
    const sgwu_dp_tunnel_t *entry;
    uint32_t teid[PDR_COUNT] = {0x101, 0x102};
    int i;

    sess.pfcp.obj.type = OGS_PFCP_OBJ_SESS_TYPE;
    s5.dst_if = OGS_PFCP_INTERFACE_CORE;
    s1.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    set_peer(&pgw, &s5, &sock, "192.0.2.20", 0x201);
    set_peer(&enb, &s1, &sock, "198.51.100.30", 0x202);
    ogs_list_add(&sess.pfcp.far_list, &s5);
    ogs_list_add(&sess.pfcp.far_list, &s1);
    set_tunnel(&pdr[UL], &sess, OGS_PFCP_INTERFACE_ACCESS, teid[UL], &s5);
    set_tunnel(&pdr[DL], &sess, OGS_PFCP_INTERFACE_CORE, teid[DL], &s1);

    ABTS_TRUE(tc, compiled(&sock) == 0);
    ogs_list_add(&sgwu_self()->sess_list, &sess);
    for (i = 0; i < PDR_COUNT; i++) {
        pdr[i].obj.type = OGS_PFCP_OBJ_PDR_TYPE;
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &teid[i],
                sizeof(teid[i]), &pdr[i].obj);
    }

    state = sgwu_dp_state_build(&sock);
    ABTS_PTR_NOTNULL(tc, state);
    if (state) {
        ABTS_TRUE(tc, state->count == 2);
        entry = sgwu_dp_lookup_teid(state, teid[UL]);
        ABTS_PTR_NOTNULL(tc, entry);
        if (entry) {
            ABTS_TRUE(tc, entry->direction == SGWU_DP_UPLINK);
            ABTS_TRUE(tc, entry->remote_teid == 0x201);
            ABTS_TRUE(tc, ogs_sockaddr_is_equal(&entry->peer, &pgw.addr));
        }
        entry = sgwu_dp_lookup_teid(state, teid[DL]);
        ABTS_PTR_NOTNULL(tc, entry);
        if (entry) {
            ABTS_TRUE(tc, entry->direction == SGWU_DP_DOWNLINK);
            ABTS_TRUE(tc, entry->remote_teid == 0x202);
            ABTS_TRUE(tc, ogs_sockaddr_is_equal(&entry->peer, &enb.addr));
            /* A published table is a snapshot of the rules. */
            s1.outer_header_creation.teid = 0x302;
            ABTS_TRUE(tc, entry->remote_teid == 0x202);
            s1.outer_header_creation.teid = 0x202;
        }
        ABTS_PTR_EQUAL(tc, NULL, sgwu_dp_lookup_teid(state, 0x103));
    }
    sgwu_dp_state_free(state);
    ABTS_PTR_EQUAL(tc, NULL, sgwu_dp_lookup_teid(NULL, teid[UL]));
    /* Workers send only from the socket group the peers were set up on. */
    ABTS_TRUE(tc, compiled(&other) == 0);

    /* Idle mode, buffering and End Marker requests keep the owner path. */
    s1.apply_action = OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s1.apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    s1.smreq_flags.send_end_marker_packets = 1;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s1.smreq_flags.value = 0;
    buffered = ogs_pkbuf_alloc(NULL, 64);
    ogs_assert(buffered);
    s1.buffered_gtpu[0] = buffered;
    s1.num_of_buffered_gtpu = 1;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s1.num_of_buffered_gtpu = 0;
    s1.buffered_gtpu[0] = NULL;
    ogs_pkbuf_free(buffered);

    /* QoS, usage and packet filters are not relayed by workers. */
    pdr[UL].qer = &qer;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    pdr[UL].qer = NULL;
    pdr[UL].qfi = 5;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    pdr[UL].qfi = 0;
    pdr[UL].num_of_urr = 1;
    pdr[UL].urr[0] = &urr;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    pdr[UL].num_of_urr = 0;
    pdr[UL].urr[0] = NULL;
    ogs_list_add(&pdr[UL].rule_list, &rule);
    ABTS_TRUE(tc, compiled(&sock) == 1);
    ogs_list_remove(&pdr[UL].rule_list, &rule);

    /* Indirect data forwarding is Access to Access. */
    s5.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s5.dst_if = OGS_PFCP_INTERFACE_CORE;

    /* Decoded outer header creation must match the node it sends to. */
    s5.outer_header_creation.addr ^= htobe32(1);
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s5.outer_header_creation.addr ^= htobe32(1);
    s5.outer_header_creation.udp4 = 1;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s5.outer_header_creation.udp4 = 0;
    s5.outer_header_creation.teid = 0;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    s5.outer_header_creation.teid = 0x201;
    pdr[UL].outer_header_removal_len = 0;
    ABTS_TRUE(tc, compiled(&sock) == 1);
    pdr[UL].outer_header_removal_len = 1;

    /* The TEID must resolve to this PDR, and the FAR must be the session's. */
    ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &teid[UL],
            sizeof(teid[UL]), &pdr[DL].obj);
    ABTS_TRUE(tc, compiled(&sock) == 1);
    ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &teid[UL],
            sizeof(teid[UL]), &pdr[UL].obj);
    ogs_list_remove(&sess.pfcp.far_list, &s5);
    ABTS_TRUE(tc, compiled(&sock) == 1);
    ogs_list_add(&sess.pfcp.far_list, &s5);
    ABTS_TRUE(tc, compiled(&sock) == 2);

    for (i = 0; i < PDR_COUNT; i++)
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &teid[i],
                sizeof(teid[i]), NULL);
    ogs_list_remove(&sgwu_self()->sess_list, &sess);
}

/* Many bearers fill the open-addressed index without losing a TEID. */
static void test_many_relays(abts_case *tc, void *data)
{
    enum { COUNT = 300 };
    static sgwu_sess_t sess;
    static ogs_pfcp_pdr_t pdr[COUNT];
    static ogs_pfcp_far_t far;
    static uint32_t teid[COUNT];
    ogs_gtp_node_t enb = {0};
    ogs_sock_t sock = {.family = AF_INET, .fd = 7};
    sgwu_dp_state_t *state;
    int i, found = 0;

    memset(&sess, 0, sizeof(sess));
    memset(pdr, 0, sizeof(pdr));
    memset(&far, 0, sizeof(far));
    far.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    set_peer(&enb, &far, &sock, "198.51.100.30", 0x9000);
    ogs_list_add(&sess.pfcp.far_list, &far);
    ogs_list_add(&sgwu_self()->sess_list, &sess);
    for (i = 0; i < COUNT; i++) {
        /* Sequential and bit-reversed TEIDs probe hash collisions. */
        teid[i] = i & 1 ? (uint32_t)i << 20 : (uint32_t)i + 1;
        set_tunnel(&pdr[i], &sess, OGS_PFCP_INTERFACE_CORE, teid[i], &far);
        pdr[i].obj.type = OGS_PFCP_OBJ_PDR_TYPE;
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &teid[i],
                sizeof(teid[i]), &pdr[i].obj);
    }

    state = sgwu_dp_state_build(&sock);
    ABTS_PTR_NOTNULL(tc, state);
    if (state) {
        ABTS_TRUE(tc, state->count == COUNT);
        for (i = 0; i < COUNT; i++) {
            const sgwu_dp_tunnel_t *entry = sgwu_dp_lookup_teid(state, teid[i]);

            if (entry && entry->teid == teid[i] &&
                    entry->direction == SGWU_DP_DOWNLINK)
                found++;
        }
        ABTS_TRUE(tc, found == COUNT);
        ABTS_TRUE(tc, state->teid_index.capacity >= 2 * COUNT);
    }
    sgwu_dp_state_free(state);

    for (i = 0; i < COUNT; i++)
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &teid[i],
                sizeof(teid[i]), NULL);
    ogs_list_remove(&sgwu_self()->sess_list, &sess);
}

abts_suite *test_sgwu_dataplane_state(abts_suite *suite)
{
    ogs_app_context_init();
    ogs_app()->pool.nf = 8;
    ogs_app()->pool.sess = 8;
    ogs_pfcp_context_init();
    sgwu_context_init();

    suite = ADD_SUITE(suite)
    abts_run_test(suite, test_bearer_relays, NULL);
    abts_run_test(suite, test_many_relays, NULL);

    sgwu_context_final();
    ogs_pfcp_context_final();
    ogs_app_context_final();
    return suite;
}
