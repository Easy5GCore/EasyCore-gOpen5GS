/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mme/mme-context.h"
#include "core/abts.h"

/*
 * Exercise the GUTI PLMN choice and the S-TMSI lookup on the production
 * context helpers, with one gummei listing two PLMNs (001/01, 315/010)
 * and no sockets or NF startup.
 */
static ogs_plmn_id_t plmn_a, plmn_b, plmn_c;

static void gummei_set(void)
{
    served_gummei_t *gummei = &mme_self()->served_gummei[0];

    memset(gummei, 0, sizeof(*gummei));
    mme_self()->num_of_served_gummei = 1;
    gummei->num_of_plmn_id = 2;
    memcpy(&gummei->plmn_id[0], &plmn_a, OGS_PLMN_ID_LEN);
    memcpy(&gummei->plmn_id[1], &plmn_b, OGS_PLMN_ID_LEN);
    gummei->num_of_mme_gid = 1;
    gummei->mme_gid[0] = 2;
    gummei->num_of_mme_code = 1;
    gummei->mme_code[0] = 1;
}

static void guti_plmn_func(abts_case *tc, void *data)
{
    served_gummei_t *gummei = &mme_self()->served_gummei[0];
    mme_ue_t ue;

    memset(&ue, 0, sizeof(ue));

    /* The PLMN of the serving TAI when the gummei lists it */
    memcpy(&ue.tai.plmn_id, &plmn_b, OGS_PLMN_ID_LEN);
    ABTS_PTR_EQUAL(tc, &gummei->plmn_id[1], mme_ue_guti_plmn_id(&ue));
    memcpy(&ue.tai.plmn_id, &plmn_a, OGS_PLMN_ID_LEN);
    ABTS_PTR_EQUAL(tc, &gummei->plmn_id[0], mme_ue_guti_plmn_id(&ue));

    /* Otherwise the first configured PLMN, as before */
    memcpy(&ue.tai.plmn_id, &plmn_c, OGS_PLMN_ID_LEN);
    ABTS_PTR_EQUAL(tc, &gummei->plmn_id[0], mme_ue_guti_plmn_id(&ue));
}

static void s_tmsi_func(abts_case *tc, void *data)
{
    ogs_hash_t *saved_hash = mme_self()->guti_ue_hash;
    mme_ue_t *ue = ogs_calloc(1, sizeof(*ue));
    mme_m_tmsi_t m_tmsi = 0x1234;
    ogs_nas_eps_guti_t guti;
    ogs_nas_plmn_id_t nas_plmn_b;

    ogs_assert(ue);
    mme_self()->guti_ue_hash = ogs_hash_make();
    ogs_assert(mme_self()->guti_ue_hash);

    /* A UE whose GUTI carries the second PLMN of the gummei */
    ogs_nas_from_plmn_id(&ue->current.guti.nas_plmn_id, &plmn_b);
    ue->current.guti.mme_gid = 2;
    ue->current.guti.mme_code = 1;
    ue->current.guti.m_tmsi = m_tmsi;
    ue->current.m_tmsi = &m_tmsi;
    ogs_hash_set(mme_self()->guti_ue_hash,
            &ue->current.guti, sizeof(ue->current.guti), ue);

    /* As the S1AP and NAS handlers build it: first PLMN, then S-TMSI */
    memset(&guti, 0, sizeof(guti));
    ogs_nas_from_plmn_id(&guti.nas_plmn_id, &plmn_a);
    guti.mme_gid = 2;
    guti.mme_code = 1;
    guti.m_tmsi = m_tmsi;
    ABTS_PTR_EQUAL(tc, NULL, mme_ue_find_by_guti(&guti));
    ABTS_PTR_EQUAL(tc, ue, mme_ue_find_by_s_tmsi(&guti));
    ogs_nas_from_plmn_id(&nas_plmn_b, &plmn_b);
    ABTS_TRUE(tc, memcmp(&guti.nas_plmn_id, &nas_plmn_b,
                sizeof(nas_plmn_b)) == 0);

    /* An unknown M-TMSI finds nothing */
    guti.m_tmsi = m_tmsi + 1;
    ABTS_PTR_EQUAL(tc, NULL, mme_ue_find_by_s_tmsi(&guti));

    ogs_hash_destroy(mme_self()->guti_ue_hash);
    mme_self()->guti_ue_hash = saved_hash;
    ogs_free(ue);
}

abts_suite *test_mme_guti(abts_suite *suite)
{
    mme_context_t *saved = ogs_memdup(mme_self(), sizeof(*saved));

    suite = ADD_SUITE(suite)

    ogs_plmn_id_build(&plmn_a, 1, 1, 2);
    ogs_plmn_id_build(&plmn_b, 315, 10, 3);
    ogs_plmn_id_build(&plmn_c, 999, 70, 2);
    gummei_set();

    abts_run_test(suite, guti_plmn_func, NULL);
    abts_run_test(suite, s_tmsi_func, NULL);

    *mme_self() = *saved;
    ogs_free(saved);
    return suite;
}
