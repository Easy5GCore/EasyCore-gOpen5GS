/*
 * Copyright (C) 2026 by Sukchan Lee <acetcom@gmail.com>
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "upf/context.h"
#include "core/abts.h"

/* How many of the index's stored keys are the klen bytes at key. */
static int count_key(ogs_hash_t *hash, const void *key, int klen)
{
    ogs_hash_index_t *hi;
    int n = 0;

    for (hi = ogs_hash_first(hash); hi; hi = ogs_hash_next(hi))
        if (ogs_hash_this_key_len(hi) == klen &&
            !memcmp(ogs_hash_this_key(hi), key, klen))
            n++;

    return n;
}

static void set_ue_ipv4(abts_case *tc, upf_sess_t *sess,
        ogs_pfcp_pdr_t *pdr, uint32_t addr)
{
    memset(&pdr->ue_ip_addr, 0, sizeof(pdr->ue_ip_addr));
    pdr->ue_ip_addr.ipv4 = 1;
    pdr->ue_ip_addr.addr = addr;
    pdr->ue_ip_addr_len = OGS_IPV4_LEN + 1;
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED,
            upf_sess_set_ue_ip(sess, OGS_PDU_SESSION_TYPE_IPV4, pdr));
}

/*
 * A session of the same PFCP node may take over a UE address. When the
 * previous session moves away, the address must still find the new owner.
 */
static void test_ue_ip_takeover(abts_case *tc, void *data)
{
    ogs_pfcp_node_t node;
    upf_sess_t *a = NULL, *b = NULL;
    ogs_pfcp_pdr_t *pdr_a = NULL, *pdr_b = NULL;
    uint32_t x = htobe32(0x0a1e6410), y = htobe32(0x0a1e6420);
    upf_multicast_domain_t domain = {.dnn = "internet"};
    ogs_pfcp_far_t multicast_far = {
        .dnn = "internet",
        .apply_action = OGS_PFCP_APPLY_ACTION_FORW,
    };
    ogs_pfcp_pdr_t multicast_pdr = {
        .dnn = "internet",
        .src_if = OGS_PFCP_INTERFACE_ACCESS,
        .src_if_type_presence = true,
        .src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS,
        .far = &multicast_far,
    };

    memset(&node, 0, sizeof(node));
    a = ogs_calloc(1, sizeof(*a));
    b = ogs_calloc(1, sizeof(*b));
    ogs_assert(a && b);
    ogs_pfcp_pool_init(&a->pfcp);
    ogs_pfcp_pool_init(&b->pfcp);
    a->pfcp_node = b->pfcp_node = &node;
    a->apn_dnn = b->apn_dnn = "internet";
    pdr_a = ogs_pfcp_pdr_add(&a->pfcp);
    pdr_b = ogs_pfcp_pdr_add(&b->pfcp);

    set_ue_ipv4(tc, a, pdr_a, x);
    set_ue_ipv4(tc, b, pdr_b, x);
    ABTS_PTR_EQUAL(tc, b, upf_sess_find_by_ipv4(x));
    domain.dev = b->ipv4->subnet->dev;
    ABTS_TRUE(tc, upf_multicast_owns_address(&domain, b, AF_INET));
    ABTS_TRUE(tc, !upf_multicast_owns_address(&domain, a, AF_INET));
    ABTS_TRUE(tc, !upf_multicast_owns_address(&domain, b, AF_INET6));
    b->apn_dnn = "ims";
    ABTS_TRUE(tc, !upf_multicast_owns_address(&domain, b, AF_INET));
    b->apn_dnn = "internet";
    ABTS_TRUE(tc,
            upf_multicast_uplink_allowed(&domain, b, &multicast_pdr, AF_INET));
    multicast_far.dnn = "ims";
    ABTS_TRUE(tc,
            !upf_multicast_uplink_allowed(&domain, b, &multicast_pdr, AF_INET));

    /* The index holds the address itself: its contents and length. */
    ABTS_INT_EQUAL(tc, 1, count_key(upf_self()->ipv4_hash, &x, OGS_IPV4_LEN));

    /* a moves to another address and frees the one it held. */
    set_ue_ipv4(tc, a, pdr_a, y);
    ABTS_PTR_EQUAL(tc, a, upf_sess_find_by_ipv4(y));
    ABTS_PTR_EQUAL(tc, b, upf_sess_find_by_ipv4(x));
    ABTS_INT_EQUAL(tc, 1, count_key(upf_self()->ipv4_hash, &x, OGS_IPV4_LEN));
    ABTS_INT_EQUAL(tc, 1, count_key(upf_self()->ipv4_hash, &y, OGS_IPV4_LEN));

    ogs_hash_set(upf_self()->ipv4_hash, &x, OGS_IPV4_LEN, NULL);
    ogs_hash_set(upf_self()->ipv4_hash, &y, OGS_IPV4_LEN, NULL);
    ogs_pfcp_ue_ip_free(a->ipv4);
    ogs_pfcp_ue_ip_free(b->ipv4);

    ogs_pfcp_sess_clear(&a->pfcp);
    ogs_pfcp_sess_clear(&b->pfcp);
    ogs_pfcp_pool_final(&a->pfcp);
    ogs_pfcp_pool_final(&b->pfcp);
    ogs_free(a);
    ogs_free(b);
}

static void test_default_ipv4_pool(abts_case *tc, void *data)
{
    enum { DYNAMIC_ADDRESSES = 1021 };
    ogs_pfcp_ue_ip_t *allocated[DYNAMIC_ADDRESSES];
    ogs_pfcp_ue_ip_t *extra = NULL;
    uint8_t dynamic[OGS_IPV4_LEN] = {0};
    uint8_t cause = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    uint32_t first = 0;
    int count = 0;

    ogs_assert(inet_pton(AF_INET, "10.30.100.2", &first) == 1);

    for (count = 0; count < DYNAMIC_ADDRESSES; count++) {
        allocated[count] = ogs_pfcp_ue_ip_alloc(&cause, AF_INET, NULL, dynamic);
        ABTS_PTR_NOTNULL(tc, allocated[count]);
        if (!allocated[count])
            break;

        ABTS_TRUE(tc, allocated[count]->addr[0] ==
                htobe32(be32toh(first) + count));
    }

    extra = ogs_pfcp_ue_ip_alloc(&cause, AF_INET, NULL, dynamic);
    ABTS_PTR_EQUAL(tc, NULL, extra);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE, cause);
    if (extra)
        ogs_pfcp_ue_ip_free(extra);

    while (count > 0)
        ogs_pfcp_ue_ip_free(allocated[--count]);
}

abts_suite *test_upf_context(abts_suite *suite)
{
    ogs_log_level_e pfcp_level = ogs_log_get_domain_level(__ogs_pfcp_domain);
    ogs_log_level_e upf_level = ogs_log_get_domain_level(__upf_log_domain);

    ogs_app_context_init();
    ogs_app()->pool.nf = 8;
    ogs_app()->pool.sess = 1024;
    ogs_app()->timer_mgr = ogs_timer_mgr_create(16);
    ogs_pfcp_context_init();
    ogs_log_set_domain_level(__ogs_pfcp_domain, pfcp_level);
    upf_context_init();
    ogs_log_set_domain_level(__upf_log_domain, upf_level);
    ogs_assert(ogs_pfcp_subnet_add(
                "10.30.100.0", "22", "10.30.100.1", NULL, "ecgtun"));
    ogs_assert(OGS_OK == ogs_pfcp_ue_pool_generate());

    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_default_ipv4_pool, NULL);
    abts_run_test(suite, test_ue_ip_takeover, NULL);

    upf_context_final();
    ogs_pfcp_context_final();
    ogs_timer_mgr_destroy(ogs_app()->timer_mgr);
    ogs_app()->timer_mgr = NULL;
    ogs_app_context_final();

    return suite;
}
