/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "amf/context.h"
#include "core/abts.h"

/*
 * Exercise the AMF's paging target and registration area selection on
 * the production context helpers, with a two-PLMN served TAI list
 * (001/01 TAC 1-2 and 315/010 TAC 1) and no sockets or NF startup.
 */
static ogs_plmn_id_t plmn_a, plmn_b;

static void tai_set(ogs_5gs_tai_t *tai, ogs_plmn_id_t *plmn_id, uint32_t tac)
{
    memset(tai, 0, sizeof(*tai));
    memcpy(&tai->plmn_id, plmn_id, OGS_PLMN_ID_LEN);
    tai->tac.v = tac;
}

static void served_tai_set(void)
{
    ogs_5gs_tai0_list_t *list0 = &amf_self()->served_tai[0].list0;
    ogs_5gs_tai2_list_t *list2 = &amf_self()->served_tai[0].list2;

    memset(amf_self()->served_tai, 0, sizeof(amf_self()->served_tai));
    amf_self()->num_of_served_tai = 1;

    /* tai: [{plmn_id: 001/01, tac: [1, 2]}, {plmn_id: 315/010, tac: 1}] */
    list0->tai[0].type = OGS_TAI0_TYPE;
    list0->tai[0].num = 2;
    memcpy(&list0->tai[0].plmn_id, &plmn_a, OGS_PLMN_ID_LEN);
    list0->tai[0].tac[0].v = 1;
    list0->tai[0].tac[1].v = 2;

    list2->type = OGS_TAI2_TYPE;
    list2->num = 1;
    tai_set(&list2->tai[0], &plmn_b, 1);
}

static bool tai_in(ogs_5gs_tai_t *tais, int n, ogs_plmn_id_t *plmn_id,
        uint32_t tac)
{
    int i;

    for (i = 0; i < n; i++)
        if (memcmp(&tais[i].plmn_id, plmn_id, OGS_PLMN_ID_LEN) == 0 &&
            tais[i].tac.v == tac)
            return true;
    return false;
}

static void gnb_ta_set(amf_gnb_t *gnb, int i, ogs_plmn_id_t *plmn_id,
        uint32_t tac)
{
    gnb->supported_ta_list[i].tac.v = tac;
    gnb->supported_ta_list[i].num_of_bplmn_list = 1;
    memcpy(&gnb->supported_ta_list[i].bplmn_list[0].plmn_id,
            plmn_id, OGS_PLMN_ID_LEN);
    if (gnb->num_of_supported_ta_list <= i)
        gnb->num_of_supported_ta_list = i + 1;
}

static void registered_tai_list_func(abts_case *tc, void *data)
{
    amf_ue_t ue;
    ogs_5gs_tai_t tais[AMF_MAX_NUM_OF_UE_TAI];
    int n;

    memset(&ue, 0, sizeof(ue));

    /* The UE's TAI comes first, then the rest of its served TAI list */
    tai_set(&ue.nr_tai, &plmn_a, 2);
    n = amf_ue_registered_tai_list(&ue, tais, AMF_MAX_NUM_OF_UE_TAI);
    ABTS_INT_EQUAL(tc, 3, n);
    ABTS_TRUE(tc, tai_in(tais, 1, &plmn_a, 2));
    ABTS_TRUE(tc, tai_in(tais, n, &plmn_a, 1));
    ABTS_TRUE(tc, tai_in(tais, n, &plmn_b, 1));

    /* An unserved TAI is paged on its own */
    tai_set(&ue.nr_tai, &plmn_a, 9);
    n = amf_ue_registered_tai_list(&ue, tais, AMF_MAX_NUM_OF_UE_TAI);
    ABTS_INT_EQUAL(tc, 1, n);
    ABTS_TRUE(tc, tai_in(tais, 1, &plmn_a, 9));
}

static void paging_target_func(abts_case *tc, void *data)
{
    amf_ue_t ue;
    amf_gnb_t *gnb = ogs_calloc(4, sizeof(*gnb));
    ogs_5gs_tai_t tais[AMF_MAX_NUM_OF_UE_TAI];
    int n;

    ogs_assert(gnb);
    memset(&ue, 0, sizeof(ue));
    tai_set(&ue.nr_tai, &plmn_a, 1);
    n = amf_ue_registered_tai_list(&ue, tais, AMF_MAX_NUM_OF_UE_TAI);

    /* gnb[0] serves another TAI of the UE's list */
    gnb_ta_set(&gnb[0], 0, &plmn_a, 2);

    /* gnb[1] announced only TAC 7: not in the list */
    gnb_ta_set(&gnb[1], 0, &plmn_a, 7);
    gnb[1].setup_complete = true;
    gnb[1].gnb_id_presence = true;
    gnb[1].gnb_id = 0x1234;

    /* gnb[2] has the UE's last gNB-ID but no completed NG Setup */
    gnb_ta_set(&gnb[2], 0, &plmn_a, 8);
    gnb[2].gnb_id_presence = true;
    gnb[2].gnb_id = 0x5678;

    /* gnb[3] announced several TAs, two of them in the list */
    gnb_ta_set(&gnb[3], 0, &plmn_a, 9);
    gnb_ta_set(&gnb[3], 1, &plmn_a, 1);
    gnb_ta_set(&gnb[3], 2, &plmn_b, 1);

    ABTS_TRUE(tc, amf_gnb_is_paging_target(&gnb[0], &ue, tais, n));
    ABTS_TRUE(tc, !amf_gnb_is_paging_target(&gnb[1], &ue, tais, n));
    ABTS_TRUE(tc, !amf_gnb_is_paging_target(&gnb[2], &ue, tais, n));
    ABTS_TRUE(tc, amf_gnb_is_paging_target(&gnb[3], &ue, tais, n));

    /* The last serving gNB is paged whatever its NG Setup TA list holds */
    ue.last_gnb_id_presence = true;
    ue.last_gnb_id = 0x1234;
    ABTS_TRUE(tc, amf_gnb_is_paging_target(&gnb[1], &ue, tais, n));

    /* ... but only while its NG association is set up */
    ue.last_gnb_id = 0x5678;
    ABTS_TRUE(tc, !amf_gnb_is_paging_target(&gnb[1], &ue, tais, n));
    ABTS_TRUE(tc, !amf_gnb_is_paging_target(&gnb[2], &ue, tais, n));

    ogs_free(gnb);
}

abts_suite *test_amf_paging(abts_suite *suite)
{
    amf_context_t *saved = ogs_memdup(amf_self(), sizeof(*saved));

    suite = ADD_SUITE(suite)

    ogs_plmn_id_build(&plmn_a, 1, 1, 2);
    ogs_plmn_id_build(&plmn_b, 315, 10, 3);
    served_tai_set();

    abts_run_test(suite, registered_tai_list_func, NULL);
    abts_run_test(suite, paging_target_func, NULL);

    *amf_self() = *saved;
    ogs_free(saved);
    return suite;
}
