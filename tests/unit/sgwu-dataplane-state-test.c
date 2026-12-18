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

/* An EPS bearer as the SGW-C installs it: one relay per direction. Each
 * test changes one rule from this baseline. */
enum { UL, DL, PDR_COUNT };

static struct bearer {
    sgwu_sess_t sess;
    ogs_pfcp_pdr_t pdr[PDR_COUNT];
    ogs_pfcp_far_t s5, s1;
    ogs_gtp_node_t pgw, enb;
    ogs_sock_t sock;
    uint32_t teid[PDR_COUNT];
} bearer;

static void bearer_open(void)
{
    int i;

    memset(&bearer, 0, sizeof(bearer));
    bearer.sock.family = AF_INET;
    bearer.sock.fd = 7;
    bearer.teid[UL] = 0x101;
    bearer.teid[DL] = 0x102;
    bearer.sess.pfcp.obj.type = OGS_PFCP_OBJ_SESS_TYPE;
    bearer.s5.dst_if = OGS_PFCP_INTERFACE_CORE;
    bearer.s1.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    set_peer(&bearer.pgw, &bearer.s5, &bearer.sock, "192.0.2.20", 0x201);
    set_peer(&bearer.enb, &bearer.s1, &bearer.sock, "198.51.100.30", 0x202);
    ogs_list_add(&bearer.sess.pfcp.far_list, &bearer.s5);
    ogs_list_add(&bearer.sess.pfcp.far_list, &bearer.s1);
    set_tunnel(&bearer.pdr[UL], &bearer.sess, OGS_PFCP_INTERFACE_ACCESS,
            bearer.teid[UL], &bearer.s5);
    set_tunnel(&bearer.pdr[DL], &bearer.sess, OGS_PFCP_INTERFACE_CORE,
            bearer.teid[DL], &bearer.s1);
    ogs_list_add(&sgwu_self()->sess_list, &bearer.sess);
    for (i = 0; i < PDR_COUNT; i++) {
        bearer.pdr[i].obj.type = OGS_PFCP_OBJ_PDR_TYPE;
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &bearer.teid[i],
                sizeof(bearer.teid[i]), &bearer.pdr[i].obj);
    }
}

static void bearer_close(void)
{
    int i;

    for (i = 0; i < PDR_COUNT; i++)
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &bearer.teid[i],
                sizeof(bearer.teid[i]), NULL);
    ogs_list_remove(&sgwu_self()->sess_list, &bearer.sess);
}

static void test_bearer_relays(abts_case *tc, void *data)
{
    sgwu_dp_state_t *state;
    const sgwu_dp_tunnel_t *entry;

    ABTS_INT_EQUAL(tc, 0, compiled(&bearer.sock));
    bearer_open();
    state = sgwu_dp_state_build(&bearer.sock);
    ABTS_PTR_NOTNULL(tc, state);
    if (state) {
        ABTS_INT_EQUAL(tc, 2, state->count);
        entry = sgwu_dp_lookup_teid(state, bearer.teid[UL]);
        ABTS_PTR_NOTNULL(tc, entry);
        if (entry) {
            ABTS_INT_EQUAL(tc, SGWU_DP_UPLINK, entry->direction);
            ABTS_INT_EQUAL(tc, 0x201, entry->remote_teid);
            ABTS_TRUE(tc, ogs_sockaddr_is_equal(&entry->peer, &bearer.pgw.addr));
        }
        entry = sgwu_dp_lookup_teid(state, bearer.teid[DL]);
        ABTS_PTR_NOTNULL(tc, entry);
        if (entry) {
            ABTS_INT_EQUAL(tc, SGWU_DP_DOWNLINK, entry->direction);
            ABTS_INT_EQUAL(tc, 0x202, entry->remote_teid);
            ABTS_TRUE(tc, ogs_sockaddr_is_equal(&entry->peer, &bearer.enb.addr));
            /* A published table is a snapshot of the rules. */
            bearer.s1.outer_header_creation.teid = 0x302;
            ABTS_INT_EQUAL(tc, 0x202, entry->remote_teid);
        }
        ABTS_PTR_EQUAL(tc, NULL, sgwu_dp_lookup_teid(state, 0x103));
    }
    sgwu_dp_state_free(state);
    ABTS_PTR_EQUAL(tc, NULL, sgwu_dp_lookup_teid(NULL, bearer.teid[UL]));
    bearer_close();
}

/* Workers send only from the socket group the peers were set up on. */
static void test_other_socket(abts_case *tc, void *data)
{
    ogs_sock_t other = {.family = AF_INET, .fd = 8};

    bearer_open();
    ABTS_INT_EQUAL(tc, 0, compiled(&other));
    bearer_close();
}

/* Idle mode, buffering and End Marker requests keep the owner path. */
static void test_owner_actions(abts_case *tc, void *data)
{
    ogs_pkbuf_t *buffered;

    bearer_open();
    bearer.s1.apply_action =
        OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    bearer.s1.smreq_flags.send_end_marker_packets = 1;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    buffered = ogs_pkbuf_alloc(NULL, 64);
    ogs_assert(buffered);
    bearer.s1.buffered_gtpu[0] = buffered;
    bearer.s1.num_of_buffered_gtpu = 1;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    ogs_pkbuf_free(buffered);
    bearer_close();
}

/* QoS, usage and packet filters are not relayed by workers. */
static void test_inspecting_rules(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t qer = {.id = 1};
    ogs_pfcp_urr_t urr = {.id = 1};
    ogs_pfcp_rule_t rule = {0};

    bearer_open();
    bearer.pdr[UL].qer = &qer;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    bearer.pdr[UL].qfi = 5;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    bearer.pdr[UL].num_of_urr = 1;
    bearer.pdr[UL].urr[0] = &urr;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    ogs_list_add(&bearer.pdr[UL].rule_list, &rule);
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();
}

/* Indirect data forwarding is Access to Access. */
static void test_indirect_forwarding(abts_case *tc, void *data)
{
    bearer_open();
    bearer.s5.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();
}

/* Decoded outer header creation must match the node it sends to, and the
 * PDR must remove the GTP-U header. */
static void test_outer_headers(abts_case *tc, void *data)
{
    bearer_open();
    bearer.s5.outer_header_creation.addr ^= htobe32(1);
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    bearer.s5.outer_header_creation.udp4 = 1;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    bearer.s5.outer_header_creation.teid = 0;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    bearer.pdr[UL].outer_header_removal_len = 0;
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();
}

/* The TEID must resolve to this PDR, and the FAR must be the session's. */
static void test_rule_ownership(abts_case *tc, void *data)
{
    bearer_open();
    ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &bearer.teid[UL],
            sizeof(bearer.teid[UL]), &bearer.pdr[DL].obj);
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();

    bearer_open();
    ogs_list_remove(&bearer.sess.pfcp.far_list, &bearer.s5);
    ABTS_INT_EQUAL(tc, 1, compiled(&bearer.sock));
    bearer_close();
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
        ABTS_INT_EQUAL(tc, COUNT, state->count);
        for (i = 0; i < COUNT; i++) {
            const sgwu_dp_tunnel_t *entry = sgwu_dp_lookup_teid(state, teid[i]);

            if (entry && entry->teid == teid[i] &&
                    entry->direction == SGWU_DP_DOWNLINK)
                found++;
        }
        ABTS_INT_EQUAL(tc, COUNT, found);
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
    abts_run_test(suite, test_other_socket, NULL);
    abts_run_test(suite, test_owner_actions, NULL);
    abts_run_test(suite, test_inspecting_rules, NULL);
    abts_run_test(suite, test_indirect_forwarding, NULL);
    abts_run_test(suite, test_outer_headers, NULL);
    abts_run_test(suite, test_rule_ownership, NULL);
    abts_run_test(suite, test_many_relays, NULL);

    sgwu_context_final();
    ogs_pfcp_context_final();
    ogs_app_context_final();
    return suite;
}
