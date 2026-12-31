/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * EAP-AKA' in the HSS without a database: the CK', IK' derivation of the
 * SWx Multimedia-Auth-Answer (TS 33.402 Annex A.2) against the test vectors
 * of RFC 5448 Appendix C.
 */

#include "ogs-crypt.h"
#include "core/abts.h"

#include "hss-context.h"
#include "hss-fd-path.h"

typedef struct aka_prime_vector_s {
    const char *anid;
    const char *autn;
    const char *ck;
    const char *ik;
    const char *ck_prime;
    const char *ik_prime;
} aka_prime_vector_t;

/* RFC 5448 Appendix C, Test Cases 1 to 4 */
static const aka_prime_vector_t vectors[] = {
    { "WLAN",
      "bb52e91c747ac3ab2a5c23d15ee351d5",
      "5349fbe098649f948f5d2e973a81c00f",
      "9744871ad32bf9bbd1dd5ce54e3e2e5a",
      "0093962d0dd84aa5684b045c9edffa04",
      "ccfc230ca74fcc96c0a5d61164f5a76c" },
    { "HRPD",
      "bb52e91c747ac3ab2a5c23d15ee351d5",
      "5349fbe098649f948f5d2e973a81c00f",
      "9744871ad32bf9bbd1dd5ce54e3e2e5a",
      "3820f0277fa5f77732b1fb1d90c1a0da",
      "db94a0ab557ef6c9ab48619ca05b9a9f" },
    { "WLAN",
      "a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0",
      "c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0",
      "b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0",
      "cd4c8e5c68f57dd1d7d7dfd0c538e577",
      "3ece6b705dbbf7dfc459a11280c65524" },
    { "HRPD",
      "a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0",
      "c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0",
      "b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0",
      "8310a71ce6f754889613da8f64d5fb46",
      "5adf14360ae838192db23f6fcb7f8c76" },
};

/* lib/crypt: ogs_kdf_ck_prime_ik_prime() with SQN xor AK = AUTN[0..5] */
static void test1_func(abts_case *tc, void *data)
{
    uint8_t autn[OGS_AUTN_LEN];
    uint8_t ck[OGS_KEY_LEN], ik[OGS_KEY_LEN];
    uint8_t ck_prime[OGS_KEY_LEN], ik_prime[OGS_KEY_LEN];
    uint8_t expected[OGS_KEY_LEN];
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(vectors); i++) {
        ogs_hex_from_string(vectors[i].autn, autn, sizeof(autn));
        ogs_hex_from_string(vectors[i].ck, ck, sizeof(ck));
        ogs_hex_from_string(vectors[i].ik, ik, sizeof(ik));

        ogs_kdf_ck_prime_ik_prime(
                (const uint8_t *)vectors[i].anid, strlen(vectors[i].anid),
                autn, ck, ik, ck_prime, ik_prime);

        ogs_hex_from_string(vectors[i].ck_prime, expected, sizeof(expected));
        ABTS_TRUE(tc, memcmp(expected, ck_prime, OGS_KEY_LEN) == 0);
        ogs_hex_from_string(vectors[i].ik_prime, expected, sizeof(expected));
        ABTS_TRUE(tc, memcmp(expected, ik_prime, OGS_KEY_LEN) == 0);
    }
}

/* HSS: the keys of the Multimedia-Auth-Answer, replaced in place */
static void test2_func(abts_case *tc, void *data)
{
    uint8_t autn[OGS_AUTN_LEN], copy[OGS_AUTN_LEN];
    uint8_t ck[OGS_KEY_LEN], ik[OGS_KEY_LEN];
    uint8_t expected[OGS_KEY_LEN];
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(vectors); i++) {
        ogs_hex_from_string(vectors[i].autn, autn, sizeof(autn));
        ogs_hex_from_string(vectors[i].ck, ck, sizeof(ck));
        ogs_hex_from_string(vectors[i].ik, ik, sizeof(ik));
        memcpy(copy, autn, sizeof(copy));

        hss_swx_eap_aka_prime_keys(vectors[i].anid, autn, ck, ik);

        ogs_hex_from_string(vectors[i].ck_prime, expected, sizeof(expected));
        ABTS_TRUE(tc, memcmp(expected, ck, OGS_KEY_LEN) == 0);
        ogs_hex_from_string(vectors[i].ik_prime, expected, sizeof(expected));
        ABTS_TRUE(tc, memcmp(expected, ik, OGS_KEY_LEN) == 0);
        ABTS_TRUE(tc, memcmp(copy, autn, sizeof(copy)) == 0);
    }
}

/* The access network identity is an input: other ANID, other keys */
static void test3_func(abts_case *tc, void *data)
{
    uint8_t autn[OGS_AUTN_LEN];
    uint8_t ck1[OGS_KEY_LEN], ik1[OGS_KEY_LEN];
    uint8_t ck2[OGS_KEY_LEN], ik2[OGS_KEY_LEN];

    ogs_hex_from_string(vectors[0].autn, autn, sizeof(autn));
    ogs_hex_from_string(vectors[0].ck, ck1, sizeof(ck1));
    ogs_hex_from_string(vectors[0].ik, ik1, sizeof(ik1));
    memcpy(ck2, ck1, sizeof(ck2));
    memcpy(ik2, ik1, sizeof(ik2));

    hss_swx_eap_aka_prime_keys("WLAN", autn, ck1, ik1);
    hss_swx_eap_aka_prime_keys("WLAN-X", autn, ck2, ik2);

    ABTS_TRUE(tc, memcmp(ck1, ck2, OGS_KEY_LEN) != 0);
    ABTS_TRUE(tc, memcmp(ik1, ik2, OGS_KEY_LEN) != 0);
}

abts_suite *test_hss_swx(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    ogs_log_install_domain(&__hss_log_domain, "hss", OGS_LOG_ERROR);

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test3_func, NULL);

    return suite;
}
