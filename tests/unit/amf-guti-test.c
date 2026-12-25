/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "amf/context.h"
#include "core/abts.h"

/*
 * Exercise the GUAMI choice by PLMN and the 5G-S-TMSI lookup on the
 * production context helpers, with a GUAMI per PLMN (001/01, 315/010;
 * the same AMF ID) and no sockets or NF startup.
 */
static ogs_plmn_id_t plmn_a, plmn_b, plmn_c;

static void guami_set(void)
{
    int i;

    memset(amf_self()->served_guami, 0, sizeof(amf_self()->served_guami));
    amf_self()->num_of_served_guami = 2;
    memcpy(&amf_self()->served_guami[0].plmn_id, &plmn_a, OGS_PLMN_ID_LEN);
    memcpy(&amf_self()->served_guami[1].plmn_id, &plmn_b, OGS_PLMN_ID_LEN);
    for (i = 0; i < 2; i++)
        ogs_amf_id_build(&amf_self()->served_guami[i].amf_id, 2, 1, 0);
}

static void guami_plmn_func(abts_case *tc, void *data)
{
    ABTS_PTR_EQUAL(tc, &amf_self()->served_guami[1],
            amf_find_served_guami_by_plmn_id(&plmn_b));
    ABTS_PTR_EQUAL(tc, &amf_self()->served_guami[0],
            amf_find_served_guami_by_plmn_id(&plmn_a));
    ABTS_PTR_EQUAL(tc, NULL, amf_find_served_guami_by_plmn_id(&plmn_c));
}

static void s_tmsi_func(abts_case *tc, void *data)
{
    ogs_hash_t *saved_hash = amf_self()->guti_ue_hash;
    amf_ue_t *ue = ogs_calloc(1, sizeof(*ue));
    amf_m_tmsi_t m_tmsi = 0x1234;
    ogs_nas_5gs_guti_t guti;
    ogs_nas_plmn_id_t nas_plmn_b;

    ogs_assert(ue);
    amf_self()->guti_ue_hash = ogs_hash_make();
    ogs_assert(amf_self()->guti_ue_hash);

    /* A UE whose 5G-GUTI carries the second GUAMI's PLMN */
    memset(&ue->current.guti, 0, sizeof(ue->current.guti));
    ogs_nas_from_plmn_id(&ue->current.guti.nas_plmn_id, &plmn_b);
    ue->current.guti.amf_id = amf_self()->served_guami[1].amf_id;
    ue->current.guti.m_tmsi = m_tmsi;
    ue->current.m_tmsi = &m_tmsi;
    ogs_hash_set(amf_self()->guti_ue_hash,
            &ue->current.guti, sizeof(ue->current.guti), ue);

    /* As the NGAP and NAS handlers build it: first GUAMI, then S-TMSI */
    memset(&guti, 0, sizeof(guti));
    ogs_nas_from_plmn_id(&guti.nas_plmn_id, &plmn_a);
    ogs_amf_id_build(&guti.amf_id, 2, 1, 0);
    guti.m_tmsi = m_tmsi;
    ABTS_PTR_EQUAL(tc, NULL, amf_ue_find_by_guti(&guti));
    ABTS_PTR_EQUAL(tc, ue, amf_ue_find_by_s_tmsi(&guti));
    ogs_nas_from_plmn_id(&nas_plmn_b, &plmn_b);
    ABTS_TRUE(tc, memcmp(&guti.nas_plmn_id, &nas_plmn_b,
                sizeof(nas_plmn_b)) == 0);

    /* An unknown 5G-TMSI finds nothing */
    guti.m_tmsi = m_tmsi + 1;
    ABTS_PTR_EQUAL(tc, NULL, amf_ue_find_by_s_tmsi(&guti));

    ogs_hash_destroy(amf_self()->guti_ue_hash);
    amf_self()->guti_ue_hash = saved_hash;
    ogs_free(ue);
}

abts_suite *test_amf_guti(abts_suite *suite)
{
    amf_context_t *saved = ogs_memdup(amf_self(), sizeof(*saved));

    suite = ADD_SUITE(suite)

    ogs_plmn_id_build(&plmn_a, 1, 1, 2);
    ogs_plmn_id_build(&plmn_b, 315, 10, 3);
    ogs_plmn_id_build(&plmn_c, 999, 70, 2);
    guami_set();

    abts_run_test(suite, guami_plmn_func, NULL);
    abts_run_test(suite, s_tmsi_func, NULL);

    *amf_self() = *saved;
    ogs_free(saved);
    return suite;
}
