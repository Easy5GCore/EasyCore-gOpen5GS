/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * SWx Multimedia-Auth-Request to the HSS for each authentication scheme
 * (TS 29.273 8.2.2.1): EAP-AKA, and EAP-AKA' with CK', IK' bound to the
 * access network identity (TS 33.402 6.2 and Annex A.2). The test checks
 * each vector with the subscriber's K and OPc.
 */

#include "test-common.h"
#include "test-fd-path.h"

#define TEST_SWX_SQN_MS 0x11223344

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
    ogs_hex_from_string(test_ue->k_string, test_ue->k, sizeof(test_ue->k));
    ogs_hex_from_string(
            test_ue->opc_string, test_ue->opc, sizeof(test_ue->opc));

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

/* security.amf of the subscriber */
static void ue_set_amf(abts_case *tc, test_ue_t *test_ue, const char *amf)
{
    mongoc_collection_t *collection = NULL;
    bson_t *key = NULL, *update = NULL;
    bson_error_t error;

    collection = mongoc_client_get_collection(
        ogs_mongoc()->client, ogs_mongoc()->name, "subscribers");
    ABTS_PTR_NOTNULL(tc, collection);
    if (!collection)
        return;

    key = BCON_NEW("imsi", BCON_UTF8(test_ue->imsi));
    update = BCON_NEW("$set", "{", "security.amf", BCON_UTF8(amf), "}");
    ABTS_TRUE(tc, mongoc_collection_update_one(
                collection, key, update, NULL, NULL, &error));

    bson_destroy(update);
    bson_destroy(key);
    mongoc_collection_destroy(collection);
}

/*
 * The vector against the UE's own computation: XRES, the AUTN's MAC, and
 * CK, IK (EAP-AKA) or CK', IK' for anid (EAP-AKA'). Returns the SQN.
 */
static uint64_t check_vector(abts_case *tc, test_ue_t *test_ue,
        test_swx_maa_t *maa, const char *scheme, const char *anid)
{
    uint8_t res[OGS_MAX_RES_LEN], ck[OGS_KEY_LEN], ik[OGS_KEY_LEN];
    uint8_t ak[OGS_AK_LEN], sqn[OGS_SQN_LEN];
    uint8_t mac_a[OGS_MAC_S_LEN]; /* MAC-A and MAC-S are 8 octets */
    int i;

    ABTS_INT_EQUAL(tc, ER_DIAMETER_SUCCESS, maa->result_code);
    ABTS_TRUE(tc, maa->vector);
    ABTS_STR_EQUAL(tc, scheme, maa->scheme);

    milenage_f2345(test_ue->opc, test_ue->k, maa->rand,
            res, ck, ik, ak, NULL);
    for (i = 0; i < OGS_SQN_LEN; i++)
        sqn[i] = maa->autn[i] ^ ak[i];
    milenage_f1(test_ue->opc, test_ue->k, maa->rand, sqn,
            maa->autn + OGS_SQN_LEN, mac_a, NULL);
    ABTS_TRUE(tc, memcmp(mac_a, maa->autn + OGS_SQN_LEN + OGS_AMF_LEN,
                OGS_MAC_S_LEN) == 0);

    ABTS_INT_EQUAL(tc, 8, maa->xres_len);
    ABTS_TRUE(tc, memcmp(res, maa->xres, 8) == 0);

    if (anid)
        ogs_kdf_ck_prime_ik_prime((const uint8_t *)anid, strlen(anid),
                maa->autn, ck, ik, ck, ik);

    ABTS_TRUE(tc, memcmp(ck, maa->ck, OGS_KEY_LEN) == 0);
    ABTS_TRUE(tc, memcmp(ik, maa->ik, OGS_KEY_LEN) == 0);

    return ogs_buffer_to_uint64(sqn, OGS_SQN_LEN);
}

/* RAND || AUTS for TEST_SWX_SQN_MS */
static void make_resync(test_ue_t *test_ue, const uint8_t *rand,
        uint8_t *resync)
{
    uint8_t ak[OGS_AK_LEN], sqn[OGS_SQN_LEN];
    uint8_t amf[OGS_AMF_LEN] = { 0, 0 };
    uint8_t *auts = resync + OGS_RAND_LEN;
    int i;

    milenage_f2345(test_ue->opc, test_ue->k, rand,
            NULL, NULL, NULL, NULL, ak);
    ogs_uint64_to_buffer(TEST_SWX_SQN_MS, OGS_SQN_LEN, sqn);
    milenage_f1(test_ue->opc, test_ue->k, rand, sqn, amf,
            NULL, auts + OGS_SQN_LEN);
    for (i = 0; i < OGS_SQN_LEN; i++)
        auts[i] = sqn[i] ^ ak[i];

    memcpy(resync, rand, OGS_RAND_LEN);
}

/*
 * EAP-AKA: plain CK and IK, the AMF of the subscriber, an ANID AVP has no
 * effect; resync.
 */
static void test1_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = NULL;
    test_swx_maa_t maa;
    uint8_t resync[OGS_RAND_LEN + OGS_AUTS_LEN];

    test_ue = ue_add(tc, "1032548701");

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL, NULL, NULL, &maa));
    check_vector(tc, test_ue, &maa, OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL);
    ABTS_INT_EQUAL(tc, 0x80, maa.autn[OGS_SQN_LEN]);
    ABTS_INT_EQUAL(tc, 0x00, maa.autn[OGS_SQN_LEN + 1]);

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, "WLAN", "WLAN", NULL,
                &maa));
    check_vector(tc, test_ue, &maa, OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL);

    /* No Authentication-Scheme is EAP-AKA */
    ABTS_INT_EQUAL(tc, OGS_OK,
            test_swx_mar(test_ue, NULL, NULL, NULL, NULL, &maa));
    check_vector(tc, test_ue, &maa, OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL);

    /* The AMF of the subscriber, separation bit or not */
    ue_set_amf(tc, test_ue, "0000");
    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL, NULL, NULL, &maa));
    check_vector(tc, test_ue, &maa, OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL);
    ABTS_INT_EQUAL(tc, 0x00, maa.autn[OGS_SQN_LEN]);

    make_resync(test_ue, maa.rand, resync);
    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL, NULL, resync, &maa));
    ABTS_TRUE(tc, check_vector(tc, test_ue, &maa,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA, NULL) ==
            TEST_SWX_SQN_MS + 32 + 1);

    ue_remove(tc, test_ue);
}

/*
 * EAP-AKA': CK', IK' for the ANID AVP (it wins over
 * SIP-Authentication-Context), AMF separation bit set even when the
 * subscriber's AMF has it clear; resync.
 */
static void test2_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = NULL;
    test_swx_maa_t maa;
    uint8_t resync[OGS_RAND_LEN + OGS_AUTS_LEN];

    test_ue = ue_add(tc, "1032548702");

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN", NULL, NULL,
                &maa));
    check_vector(tc, test_ue, &maa,
            OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN");
    ABTS_INT_EQUAL(tc, 0x80, maa.autn[OGS_SQN_LEN]);

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN", "HRPD", NULL,
                &maa));
    check_vector(tc, test_ue, &maa,
            OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN");

    ue_set_amf(tc, test_ue, "0000");
    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN", NULL, NULL,
                &maa));
    check_vector(tc, test_ue, &maa,
            OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN");
    ABTS_INT_EQUAL(tc, 0x80, maa.autn[OGS_SQN_LEN]);
    ABTS_INT_EQUAL(tc, 0x00, maa.autn[OGS_SQN_LEN + 1]);

    make_resync(test_ue, maa.rand, resync);
    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN", NULL, resync,
                &maa));
    ABTS_TRUE(tc, check_vector(tc, test_ue, &maa,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN") ==
            TEST_SWX_SQN_MS + 32 + 1);

    ue_remove(tc, test_ue);
}

/*
 * EAP-AKA': the access network identity from SIP-Authentication-Context;
 * refused without one (DIAMETER_MISSING_AVP); other schemes refused.
 */
static void test3_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = NULL;
    test_swx_maa_t maa;

    test_ue = ue_add(tc, "1032548703");

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, NULL, "WLAN", NULL,
                &maa));
    check_vector(tc, test_ue, &maa,
            OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, "WLAN");

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                OGS_DIAM_SWX_AUTH_SCHEME_EAP_AKA_QUOT, NULL, NULL, NULL,
                &maa));
    ABTS_INT_EQUAL(tc, ER_DIAMETER_MISSING_AVP, maa.result_code);
    ABTS_TRUE(tc, !maa.vector);

    ABTS_INT_EQUAL(tc, OGS_OK, test_swx_mar(test_ue,
                "EAP-SIM", "WLAN", NULL, NULL, &maa));
    ABTS_INT_EQUAL(tc,
            OGS_DIAM_CX_ERROR_AUTH_SCHEME_NOT_SUPPORTED, maa.result_code);
    ABTS_TRUE(tc, !maa.vector);

    ue_remove(tc, test_ue);
}

abts_suite *test_swx(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test3_func, NULL);

    return suite;
}
