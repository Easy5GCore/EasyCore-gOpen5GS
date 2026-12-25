/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mme/mme-context.h"
#include "core/abts.h"

/*
 * Exercise the MME's paging target and registered TAI list selection on
 * the production context helpers, with a two-PLMN served TAI list
 * (001/01 TAC 1-2 and 315/010 TAC 1) and no sockets or NF startup.
 */
static ogs_plmn_id_t plmn_a, plmn_b;

static void tai_set(ogs_eps_tai_t *tai, ogs_plmn_id_t *plmn_id, uint16_t tac)
{
    memset(tai, 0, sizeof(*tai));
    memcpy(&tai->plmn_id, plmn_id, OGS_PLMN_ID_LEN);
    tai->tac = tac;
}

static void served_tai_set(void)
{
    ogs_eps_tai0_list_t *list0 = &mme_self()->served_tai[0].list0;
    ogs_eps_tai2_list_t *list2 = &mme_self()->served_tai[0].list2;

    memset(mme_self()->served_tai, 0, sizeof(mme_self()->served_tai));
    mme_self()->num_of_served_tai = 1;

    /* tai: [{plmn_id: 001/01, tac: [1, 2]}, {plmn_id: 315/010, tac: 1}] */
    list0->tai[0].type = OGS_TAI0_TYPE;
    list0->tai[0].num = 2;
    memcpy(&list0->tai[0].plmn_id, &plmn_a, OGS_PLMN_ID_LEN);
    list0->tai[0].tac[0] = 1;
    list0->tai[0].tac[1] = 2;

    list2->type = OGS_TAI2_TYPE;
    list2->num = 1;
    tai_set(&list2->tai[0], &plmn_b, 1);
}

static bool tai_in(ogs_eps_tai_t *tais, int n, ogs_plmn_id_t *plmn_id,
        uint16_t tac)
{
    ogs_eps_tai_t tai;
    int i;

    tai_set(&tai, plmn_id, tac);
    for (i = 0; i < n; i++)
        if (memcmp(&tais[i], &tai, sizeof(tai)) == 0)
            return true;
    return false;
}

static void registered_tai_list_func(abts_case *tc, void *data)
{
    mme_ue_t ue;
    ogs_eps_tai_t tais[MME_MAX_NUM_OF_UE_TAI];
    int n;

    memset(&ue, 0, sizeof(ue));

    /* The UE's TAI comes first, then the rest of its served TAI list */
    tai_set(&ue.tai, &plmn_a, 2);
    n = mme_ue_registered_tai_list(&ue, tais, MME_MAX_NUM_OF_UE_TAI);
    ABTS_INT_EQUAL(tc, 3, n);
    ABTS_TRUE(tc, memcmp(&tais[0], &ue.tai, sizeof(ue.tai)) == 0);
    ABTS_TRUE(tc, tai_in(tais, n, &plmn_a, 1));
    ABTS_TRUE(tc, tai_in(tais, n, &plmn_b, 1));

    /* An unserved TAI is paged on its own */
    tai_set(&ue.tai, &plmn_a, 9);
    n = mme_ue_registered_tai_list(&ue, tais, MME_MAX_NUM_OF_UE_TAI);
    ABTS_INT_EQUAL(tc, 1, n);
    ABTS_TRUE(tc, memcmp(&tais[0], &ue.tai, sizeof(ue.tai)) == 0);
}

static void paging_target_func(abts_case *tc, void *data)
{
    mme_ue_t ue;
    mme_enb_t *enb = ogs_calloc(4, sizeof(*enb));
    ogs_eps_tai_t tais[MME_MAX_NUM_OF_UE_TAI];
    int n;

    ogs_assert(enb);
    memset(&ue, 0, sizeof(ue));
    tai_set(&ue.tai, &plmn_a, 1);
    n = mme_ue_registered_tai_list(&ue, tais, MME_MAX_NUM_OF_UE_TAI);

    /* enb[0] serves another TAI of the UE's list */
    enb[0].num_of_supported_ta_list = 1;
    tai_set(&enb[0].supported_ta_list[0], &plmn_a, 2);

    /* enb[1] announced only TAC 7: not in the list */
    enb[1].num_of_supported_ta_list = 1;
    tai_set(&enb[1].supported_ta_list[0], &plmn_a, 7);
    enb[1].setup_complete = true;
    enb[1].enb_id_presence = true;
    enb[1].enb_id = 0x1234;

    /* enb[2] has the UE's last eNB-ID but no completed S1 Setup */
    enb[2].num_of_supported_ta_list = 1;
    tai_set(&enb[2].supported_ta_list[0], &plmn_a, 8);
    enb[2].enb_id_presence = true;
    enb[2].enb_id = 0x5678;

    /* enb[3] announced several TAs, two of them in the list */
    enb[3].num_of_supported_ta_list = 3;
    tai_set(&enb[3].supported_ta_list[0], &plmn_a, 9);
    tai_set(&enb[3].supported_ta_list[1], &plmn_a, 1);
    tai_set(&enb[3].supported_ta_list[2], &plmn_b, 1);

    ABTS_TRUE(tc, mme_enb_is_paging_target(&enb[0], &ue, tais, n));
    ABTS_TRUE(tc, !mme_enb_is_paging_target(&enb[1], &ue, tais, n));
    ABTS_TRUE(tc, !mme_enb_is_paging_target(&enb[2], &ue, tais, n));
    ABTS_TRUE(tc, mme_enb_is_paging_target(&enb[3], &ue, tais, n));

    /* The last serving eNB is paged whatever its S1 Setup TA list holds */
    ue.last_enb_id_presence = true;
    ue.last_enb_id = 0x1234;
    ABTS_TRUE(tc, mme_enb_is_paging_target(&enb[1], &ue, tais, n));

    /* ... but only while its S1 association is set up */
    ue.last_enb_id = 0x5678;
    ABTS_TRUE(tc, !mme_enb_is_paging_target(&enb[1], &ue, tais, n));
    ABTS_TRUE(tc, !mme_enb_is_paging_target(&enb[2], &ue, tais, n));

    ogs_free(enb);
}

abts_suite *test_mme_paging(abts_suite *suite)
{
    mme_context_t *saved = ogs_memdup(mme_self(), sizeof(*saved));

    suite = ADD_SUITE(suite)

    ogs_plmn_id_build(&plmn_a, 1, 1, 2);
    ogs_plmn_id_build(&plmn_b, 315, 10, 3);
    served_tai_set();

    abts_run_test(suite, registered_tai_list_func, NULL);
    abts_run_test(suite, paging_target_func, NULL);

    *mme_self() = *saved;
    ogs_free(saved);
    return suite;
}
