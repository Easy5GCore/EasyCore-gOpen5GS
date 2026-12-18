/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "upf/context.h"
#include "upf/dataplane/state.h"
#include "core/abts.h"

abts_suite *test_upf_dataplane_state(abts_suite *suite);

static void check_ineligible(abts_case *tc)
{
    upf_dp_state_t *state = upf_dp_state_build();

    ABTS_PTR_NOTNULL(tc, state);
    if (state)
        ABTS_TRUE(tc, state->count == 0);
    upf_dp_state_free(state);
}

static void check_epc_bearer(abts_case *tc, uint32_t teid,
        uint32_t downlink_teid, uint64_t uplink_bps)
{
    upf_dp_state_t *state = upf_dp_state_build();
    const upf_dp_session_t *entry;

    ABTS_PTR_NOTNULL(tc, state);
    if (!state)
        return;
    ABTS_TRUE(tc, state->count == 1);
    entry = upf_dp_lookup_teid(state, teid);
    ABTS_PTR_NOTNULL(tc, entry);
    if (entry) {
        /* Workers send the plain G-PDU header without a QFI. */
        ABTS_TRUE(tc, entry->uplink_qfi == 0 && entry->downlink_qfi == 0);
        ABTS_TRUE(tc, entry->uplink_bps == uplink_bps);
        ABTS_TRUE(tc, entry->downlink_teid == downlink_teid);
    }
    upf_dp_state_free(state);
}

static void test_default_5gc_rules(abts_case *tc, void *data)
{
    enum { UL, DL, CP_TO_UP, UP_TO_CP, PDR_COUNT };
    upf_sess_t sess = {0};
    ogs_pfcp_pdr_t pdr[PDR_COUNT] = {0};
    ogs_pfcp_far_t n3 = {0}, n6 = {0}, cp = {0};
    ogs_pfcp_urr_t urr = {.id = 1};
    ogs_pfcp_qer_t qer = {.id = 1, .qfi = 1};
    ogs_pfcp_bar_t bar = {0};
    ogs_pfcp_rule_t rs = {0};
    ogs_pfcp_dev_t tun = {.fd = 8};
    ogs_pfcp_subnet_t net4 = {.family = AF_INET, .dev = &tun};
    ogs_pfcp_subnet_t net6 = {.family = AF_INET6, .dev = &tun};
    ogs_pfcp_ue_ip_t ue4 = {.subnet = &net4};
    ogs_pfcp_ue_ip_t ue6 = {.subnet = &net6};
    ogs_gtp_node_t peer = {0};
    ogs_sock_t socket = {.family = AF_INET, .fd = 7};
    upf_dp_state_t *state;
    const upf_dp_session_t *entry;
    uint8_t alternate_ipv6[OGS_IPV6_LEN];
    uint32_t uplink_teid = 11;
    int i;

    sess.pfcp.obj.type = OGS_PFCP_OBJ_SESS_TYPE;
    sess.pfcp.bar = &bar;
    sess.apn_dnn = (char *)"internet";
    sess.upf_n4_seid = 9;
    sess.ipv4 = &ue4;
    sess.ipv6 = &ue6;
    ogs_assert(inet_pton(AF_INET, "10.30.100.2", ue4.addr) == 1);
    ogs_assert(inet_pton(AF_INET6, "2001:db8:cafe:1::2", ue6.addr) == 1);
    net4.sub.mask[0] = htobe32(0xfffffc00);
    net6.sub.mask[0] = htobe32(0xffffffff);
    net6.sub.mask[1] = htobe32(0xffff0000);
    net4.sub.sub[0] = ue4.addr[0] & net4.sub.mask[0];
    net6.sub.sub[0] = ue6.addr[0] & net6.sub.mask[0];
    net6.sub.sub[1] = ue6.addr[1] & net6.sub.mask[1];

    qer.mbr.uplink = UINT64_C(25000000000);
    qer.mbr.downlink = UINT64_C(24000000000);
    urr.meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    urr.rep_triggers.volume_threshold = true;
    urr.vol_threshold.tovol = true;
    urr.vol_threshold.total_volume = 100 * 1024 * 1024;
    ogs_list_add(&sess.pfcp.qer_list, &qer);
    ogs_list_add(&sess.pfcp.urr_list, &urr);

    peer.sock = &socket;
    peer.addr.ogs_sa_family = AF_INET;
    peer.addr.sin.sin_port = htobe16(2152);
    ogs_assert(inet_pton(AF_INET, "192.0.2.10", &peer.addr.sin.sin_addr) == 1);
    n3.dnn = sess.apn_dnn;
    n3.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    n3.dst_if_type_presence = true;
    n3.dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;
    n3.apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    n3.outer_header_creation.gtpu4 = 1;
    n3.outer_header_creation.teid = 12;
    n3.outer_header_creation.addr = peer.addr.sin.sin_addr.s_addr;
    n3.gnode = &peer;
    n6.dnn = sess.apn_dnn;
    n6.dst_if = OGS_PFCP_INTERFACE_CORE;
    n6.dst_if_type_presence = true;
    n6.dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;
    n6.apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    cp.dst_if = OGS_PFCP_INTERFACE_CP_FUNCTION;
    cp.apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    ogs_list_add(&sess.pfcp.far_list, &n3);
    ogs_list_add(&sess.pfcp.far_list, &n6);
    ogs_list_add(&sess.pfcp.far_list, &cp);

    pdr[UL].dnn = pdr[DL].dnn = pdr[UP_TO_CP].dnn = sess.apn_dnn;
    pdr[UL].far = &n6;
    pdr[DL].far = pdr[CP_TO_UP].far = &n3;
    pdr[UP_TO_CP].far = &cp;
    pdr[UL].src_if = pdr[UP_TO_CP].src_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr[UL].src_if_type_presence = pdr[UP_TO_CP].src_if_type_presence = true;
    pdr[UL].src_if_type = pdr[UP_TO_CP].src_if_type =
        OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;
    pdr[UL].qfi = 1;
    pdr[UL].qer = pdr[DL].qer = pdr[CP_TO_UP].qer = &qer;
    pdr[DL].src_if = OGS_PFCP_INTERFACE_CORE;
    pdr[DL].src_if_type_presence = true;
    pdr[DL].src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;
    pdr[DL].ue_ip_addr_len = 1 + OGS_IPV4_LEN + OGS_IPV6_LEN;
    pdr[DL].ue_ip_addr.sd = OGS_PFCP_UE_IP_DST;
    pdr[DL].ue_ip_addr.ipv4 = pdr[DL].ue_ip_addr.ipv6 = 1;
    pdr[DL].ue_ip_addr.both.addr = ue4.addr[0];
    memcpy(pdr[DL].ue_ip_addr.both.addr6, ue6.addr, OGS_IPV6_LEN);
    pdr[DL].num_of_urr = 1;
    pdr[DL].urr[0] = &urr;
    pdr[CP_TO_UP].src_if = OGS_PFCP_INTERFACE_CP_FUNCTION;
    pdr[UL].f_teid.teid = pdr[UP_TO_CP].f_teid.teid = uplink_teid;
    pdr[CP_TO_UP].f_teid.teid = 13;
    pdr[UL].f_teid_len = pdr[CP_TO_UP].f_teid_len = pdr[UP_TO_CP].f_teid_len = 9;
    pdr[UL].f_teid.ipv4 = pdr[CP_TO_UP].f_teid.ipv4 = pdr[UP_TO_CP].f_teid.ipv4 = 1;
    for (i = 0; i < PDR_COUNT; i++) {
        pdr[i].sess = &sess.pfcp;
        if (i != DL) {
            pdr[i].outer_header_removal_len = 1;
            pdr[i].outer_header_removal.description =
                OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
        }
        ogs_list_add(&sess.pfcp.pdr_list, &pdr[i]);
    }
    rs.ipfw.proto = IPPROTO_ICMPV6;
    ogs_list_add(&pdr[UP_TO_CP].rule_list, &rs);

    check_ineligible(tc);
    ogs_list_add(&upf_self()->sess_list, &sess);
    ogs_hash_set(upf_self()->ipv4_hash, ue4.addr, OGS_IPV4_LEN, &sess);
    ogs_hash_set(upf_self()->ipv6_hash, ue6.addr,
            OGS_IPV6_DEFAULT_PREFIX_LEN / 8, &sess);
    ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &uplink_teid,
            sizeof(uplink_teid), &sess.pfcp.obj);

    state = upf_dp_state_build();
    ABTS_PTR_NOTNULL(tc, state);
    if (state) {
        ABTS_TRUE(tc, state->count == 1);
        entry = upf_dp_lookup_teid(state, uplink_teid);
        ABTS_PTR_NOTNULL(tc, entry);
        if (entry) {
            ABTS_PTR_EQUAL(tc, state->sessions, entry);
            ABTS_PTR_EQUAL(tc, &tun, entry->dev4);
            ABTS_PTR_EQUAL(tc, &tun, entry->dev6);
            ABTS_PTR_EQUAL(tc, &socket, entry->n3);
            ABTS_TRUE(tc, entry->seid == 9);
            ABTS_TRUE(tc, entry->downlink_teid == 12);
            ABTS_TRUE(tc, entry->uplink_qfi == 1 && entry->downlink_qfi == 1);
            ABTS_TRUE(tc, entry->uplink_bps == UINT64_C(25000000000));
            ABTS_TRUE(tc, entry->downlink_bps == UINT64_C(24000000000));
            ABTS_TRUE(tc, entry->urr_count[UPF_DP_UPLINK] == 0);
            ABTS_TRUE(tc, entry->urr_count[UPF_DP_DOWNLINK] == 1);
            ABTS_TRUE(tc, entry->urr_ids[UPF_DP_DOWNLINK][0] == 1);
            ABTS_PTR_EQUAL(tc, entry, upf_dp_lookup_ip(state, AF_INET,
                    (const uint8_t *)ue4.addr));
            memcpy(alternate_ipv6, ue6.addr, sizeof(alternate_ipv6));
            alternate_ipv6[15] ^= 1;
            ABTS_PTR_EQUAL(tc, entry,
                    upf_dp_lookup_ip(state, AF_INET6, alternate_ipv6));
            alternate_ipv6[7] ^= 1;
            ABTS_PTR_EQUAL(tc, NULL,
                    upf_dp_lookup_ip(state, AF_INET6, alternate_ipv6));
            ABTS_PTR_EQUAL(tc, NULL, upf_dp_lookup_teid(state, 13));

            /* Simulate a valid replacement without mutating readers' view. */
            n3.outer_header_creation.teid = 99;
            qer.mbr.uplink = UINT64_C(1000000000);
            ABTS_TRUE(tc, entry->downlink_teid == 12);
            ABTS_TRUE(tc, entry->uplink_bps == UINT64_C(25000000000));
        }
    }
    upf_dp_state_free(state);

    rs.ipfw.proto = IPPROTO_UDP;
    check_ineligible(tc);
    rs.ipfw.proto = IPPROTO_ICMPV6;
    n3.apply_action = OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP;
    check_ineligible(tc);
    n3.apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    qer.gate_status.downlink = OGS_PFCP_GATE_CLOSE;
    check_ineligible(tc);
    qer.gate_status.downlink = OGS_PFCP_GATE_OPEN;
    n6.dnn = (char *)"other";
    check_ineligible(tc);
    n6.dnn = sess.apn_dnn;
    n3.outer_header_creation.addr ^= 1;
    check_ineligible(tc);
    n3.outer_header_creation.addr ^= 1;
    urr.rep_triggers.time_threshold = 1;
    check_ineligible(tc);
    urr.rep_triggers.time_threshold = 0;

    /* An EPC default bearer has no QFI. Its QER carries the APN-AMBR only
     * when one is set, and its uplink PDR repeats the UE address as the
     * source. */
    pdr[UL].qfi = 0;
    qer.qfi = 0;
    pdr[UL].ue_ip_addr_len = pdr[DL].ue_ip_addr_len;
    pdr[UL].ue_ip_addr = pdr[DL].ue_ip_addr;
    pdr[UL].ue_ip_addr.sd = OGS_PFCP_UE_IP_SRC;
    check_epc_bearer(tc, uplink_teid, 99, UINT64_C(1000000000));
    pdr[UL].qer = pdr[DL].qer = NULL;
    check_epc_bearer(tc, uplink_teid, 99, 0);

    /* A QFI needs its QER, and the uplink address must be the lease. */
    pdr[UL].qfi = 1;
    check_ineligible(tc);
    pdr[UL].qfi = 0;
    pdr[UL].qer = &qer;
    check_ineligible(tc);
    pdr[UL].qer = NULL;
    pdr[UL].ue_ip_addr.sd = OGS_PFCP_UE_IP_DST;
    check_ineligible(tc);
    pdr[UL].ue_ip_addr.sd = OGS_PFCP_UE_IP_SRC;
    pdr[UL].ue_ip_addr.both.addr ^= htobe32(1);
    check_ineligible(tc);
    pdr[UL].ue_ip_addr.both.addr ^= htobe32(1);
    pdr[UL].ue_ip_addr.both.addr6[7] ^= 1;
    check_ineligible(tc);
    pdr[UL].ue_ip_addr.both.addr6[7] ^= 1;
    pdr[UL].ue_ip_addr.ipv6 = 0;
    check_ineligible(tc);
    pdr[UL].ue_ip_addr.ipv6 = 1;
    /* A QER with a QFI still requires the same QFI on the uplink PDR. */
    qer.qfi = 1;
    pdr[UL].qer = pdr[DL].qer = &qer;
    check_ineligible(tc);
    pdr[UL].qfi = 1;
    pdr[UL].ue_ip_addr_len = 0;

    ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &uplink_teid,
            sizeof(uplink_teid), NULL);
    check_ineligible(tc);
    ogs_hash_set(upf_self()->ipv4_hash, ue4.addr, OGS_IPV4_LEN, NULL);
    ogs_hash_set(upf_self()->ipv6_hash, ue6.addr,
            OGS_IPV6_DEFAULT_PREFIX_LEN / 8, NULL);
    ogs_list_remove(&upf_self()->sess_list, &sess);
}

static void test_batched_usage(abts_case *tc, void *data)
{
    static const uint16_t sizes[] = {100, 200, 300};
    upf_sess_t sess = {0};
    ogs_pfcp_urr_t urr = {.id = 1};
    upf_sess_urr_acc_t *usage = &sess.urr_acc[0];

    urr.rep_triggers.volume_threshold = 1;
    urr.vol_threshold.tovol = 1;
    urr.vol_threshold.total_volume = 1000;
    upf_sess_urr_acc_add_batch(&sess, &urr, 600, sizes, OGS_ARRAY_SIZE(sizes), 100, false);
    upf_sess_urr_acc_add_batch(&sess, &urr, 100, sizes, 1, 200, true);

    ABTS_TRUE(tc, usage->measurement_started);
    ABTS_TRUE(tc, usage->total_pkts == 4 && usage->total_octets == 700);
    ABTS_TRUE(tc, usage->ul_pkts == 1 && usage->ul_octets == 100);
    ABTS_TRUE(tc, usage->dl_pkts == 3 && usage->dl_octets == 600);
    ABTS_TRUE(tc, usage->time_of_first_packet == 100 && usage->time_of_last_packet == 200);
}

abts_suite *test_upf_dataplane_state(abts_suite *suite)
{
    ogs_app_context_init();
    ogs_app()->pool.nf = 8;
    ogs_app()->pool.sess = 8;
    ogs_pfcp_context_init();
    upf_context_init();

    suite = ADD_SUITE(suite)
    abts_run_test(suite, test_default_5gc_rules, NULL);
    abts_run_test(suite, test_batched_usage, NULL);

    upf_context_final();
    ogs_pfcp_context_final();
    ogs_app_context_final();
    return suite;
}
