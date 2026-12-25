/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "mme/emm-build.h"
#include "core/abts.h"

/*
 * Exercise combined_attach_without_sgsap on the production Attach Accept
 * and TAU Accept builders: decode what the MME would send for a combined
 * attach/TAU with and without the option, and with and without SGsAP for
 * the UE's TAI. No sockets, Diameter or NF startup.
 */
static mme_csmap_t csmap;

static void ue_init(mme_ue_t *ue, bool with_sgsap)
{
    memset(ue, 0, sizeof(*ue));
    ogs_plmn_id_build(&ue->tai.plmn_id, 1, 1, 2);
    ue->tai.tac = 1;
    ue->network_access_mode = OGS_NETWORK_ACCESS_MODE_PACKET_AND_CIRCUIT;
    ue->csmap = with_sgsap ? &csmap : NULL;
}

static void attach_accept_check(abts_case *tc, mme_ue_t *ue,
        uint8_t result, bool cause_18)
{
    ogs_nas_eps_message_t message;
    ogs_nas_eps_attach_accept_t *accept = &message.emm.attach_accept;
    ogs_pkbuf_t *esmbuf, *pkbuf;

    esmbuf = ogs_pkbuf_alloc(NULL, 8);
    ogs_assert(esmbuf);
    memset(ogs_pkbuf_put(esmbuf, 4), 0, 4);

    pkbuf = emm_build_attach_accept(ue, esmbuf);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    if (!pkbuf)
        return;

    memset(&message, 0, sizeof(message));
    ABTS_INT_EQUAL(tc, OGS_OK, ogs_nas_emm_decode(&message, pkbuf));
    ABTS_INT_EQUAL(tc, result, accept->eps_attach_result.result);
    ABTS_INT_EQUAL(tc, cause_18, !!(accept->presencemask &
                OGS_NAS_EPS_ATTACH_ACCEPT_EMM_CAUSE_PRESENT));
    if (cause_18)
        ABTS_INT_EQUAL(tc, OGS_NAS_EMM_CAUSE_CS_DOMAIN_NOT_AVAILABLE,
                accept->emm_cause);
    ogs_pkbuf_free(pkbuf);
}

static void tau_accept_check(abts_case *tc, mme_ue_t *ue,
        uint8_t result, bool cause_18)
{
    ogs_nas_eps_message_t message;
    ogs_nas_eps_tracking_area_update_accept_t *accept =
        &message.emm.tracking_area_update_accept;
    ogs_pkbuf_t *pkbuf;

    pkbuf = emm_build_tau_accept(ue);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    if (!pkbuf)
        return;

    memset(&message, 0, sizeof(message));
    ABTS_INT_EQUAL(tc, OGS_OK, ogs_nas_emm_decode(&message, pkbuf));
    ABTS_INT_EQUAL(tc, result, accept->eps_update_result.result);
    ABTS_INT_EQUAL(tc, cause_18, !!(accept->presencemask &
            OGS_NAS_EPS_TRACKING_AREA_UPDATE_ACCEPT_EMM_CAUSE_PRESENT));
    if (cause_18)
        ABTS_INT_EQUAL(tc, OGS_NAS_EMM_CAUSE_CS_DOMAIN_NOT_AVAILABLE,
                accept->emm_cause);
    ogs_pkbuf_free(pkbuf);
}

static void combined_attach_func(abts_case *tc, void *data)
{
    mme_ue_t ue;

    /* Default: combined attach is served as requested */
    mme_self()->combined_attach_eps_only = false;
    ue_init(&ue, false);
    ue.nas_eps.attach.value = OGS_NAS_ATTACH_TYPE_COMBINED_EPS_IMSI_ATTACH;
    attach_accept_check(tc, &ue,
            OGS_NAS_ATTACH_TYPE_COMBINED_EPS_IMSI_ATTACH, false);

    /* eps_only, no SGsAP for the TAI: EPS only, cause #18 */
    mme_self()->combined_attach_eps_only = true;
    ue_init(&ue, false);
    ue.nas_eps.attach.value = OGS_NAS_ATTACH_TYPE_COMBINED_EPS_IMSI_ATTACH;
    attach_accept_check(tc, &ue, OGS_NAS_ATTACH_TYPE_EPS_ATTACH, true);

    /* eps_only with SGsAP for the TAI: still combined */
    ue_init(&ue, true);
    ue.nas_eps.attach.value = OGS_NAS_ATTACH_TYPE_COMBINED_EPS_IMSI_ATTACH;
    attach_accept_check(tc, &ue,
            OGS_NAS_ATTACH_TYPE_COMBINED_EPS_IMSI_ATTACH, false);

    /* eps_only leaves an EPS attach alone */
    ue_init(&ue, false);
    ue.nas_eps.attach.value = OGS_NAS_ATTACH_TYPE_EPS_ATTACH;
    attach_accept_check(tc, &ue, OGS_NAS_ATTACH_TYPE_EPS_ATTACH, false);

    mme_self()->combined_attach_eps_only = false;
}

static void combined_tau_func(abts_case *tc, void *data)
{
    mme_ue_t ue;

    /* Default: combined TA/LA updated */
    mme_self()->combined_attach_eps_only = false;
    ue_init(&ue, false);
    ue.nas_eps.update.value = OGS_NAS_EPS_UPDATE_TYPE_COMBINED_TA_LA_UPDATING;
    tau_accept_check(tc, &ue,
            OGS_NAS_EPS_UPDATE_RESULT_COMBINED_TA_LA_UPDATED, false);

    /* eps_only, no SGsAP for the TAI: TA updated, cause #18 */
    mme_self()->combined_attach_eps_only = true;
    ue_init(&ue, false);
    ue.nas_eps.update.value =
        OGS_NAS_EPS_UPDATE_TYPE_COMBINED_TA_LA_UPDATING_WITH_IMSI_ATTACH;
    tau_accept_check(tc, &ue, OGS_NAS_EPS_UPDATE_RESULT_TA_UPDATED, true);

    /* eps_only with SGsAP for the TAI: still combined */
    ue_init(&ue, true);
    ue.nas_eps.update.value = OGS_NAS_EPS_UPDATE_TYPE_COMBINED_TA_LA_UPDATING;
    tau_accept_check(tc, &ue,
            OGS_NAS_EPS_UPDATE_RESULT_COMBINED_TA_LA_UPDATED, false);

    /* eps_only leaves a TA updating alone */
    ue_init(&ue, false);
    ue.nas_eps.update.value = OGS_NAS_EPS_UPDATE_TYPE_TA_UPDATING;
    tau_accept_check(tc, &ue, OGS_NAS_EPS_UPDATE_RESULT_TA_UPDATED, false);

    mme_self()->combined_attach_eps_only = false;
}

abts_suite *test_mme_combined_attach(abts_suite *suite)
{
    mme_context_t *saved = ogs_memdup(mme_self(), sizeof(*saved));
    ogs_eps_tai2_list_t *list2 = &mme_self()->served_tai[0].list2;

    suite = ADD_SUITE(suite)

    memset(&csmap, 0, sizeof(csmap));
    memset(mme_self()->served_tai, 0, sizeof(mme_self()->served_tai));
    mme_self()->num_of_served_tai = 1;
    list2->type = OGS_TAI2_TYPE;
    list2->num = 1;
    ogs_plmn_id_build(&list2->tai[0].plmn_id, 1, 1, 2);
    list2->tai[0].tac = 1;
    mme_self()->time.t3412.value = 3240;
    ogs_list_init(&mme_self()->emerg_list);

    abts_run_test(suite, combined_attach_func, NULL);
    abts_run_test(suite, combined_tau_func, NULL);

    *mme_self() = *saved;
    ogs_free(saved);
    return suite;
}
