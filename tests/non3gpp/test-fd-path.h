/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef TEST_FD_PATH_H
#define TEST_FD_PATH_H

#ifdef __cplusplus
extern "C" {
#endif

#include "ogs-diameter-cx.h"
#include "ogs-diameter-s6a.h"
#include "ogs-diameter-swx.h"

#include "ogs-diameter-rx.h"
#include "ogs-diameter-s6b.h"

int test_fd_init(void);
void test_fd_final(void);

int test_swx_init(void);
void test_swx_final(void);

void test_swx_send(test_sess_t *sess, bool handover_ind,
        int (*gtp_send)(test_sess_t *sess, bool handover_ind));

/* Multimedia-Auth-Answer seen by test_swx_mar() */
typedef struct test_swx_maa_s {
    uint32_t result_code;       /* Result-Code or Experimental-Result-Code */
    bool vector;                /* SIP-Auth-Data-Item present */
    char scheme[32];            /* SIP-Authentication-Scheme */
    uint8_t rand[OGS_RAND_LEN];
    uint8_t autn[OGS_AUTN_LEN];
    uint8_t xres[OGS_MAX_RES_LEN];
    int xres_len;
    uint8_t ck[OGS_KEY_LEN];    /* Confidentiality-Key */
    uint8_t ik[OGS_KEY_LEN];    /* Integrity-Key */
} test_swx_maa_t;

/*
 * One Multimedia-Auth-Request, waiting up to 5 s for its answer. Each of
 * scheme (SIP-Authentication-Scheme), anid (ANID), context
 * (SIP-Authentication-Context in the SIP-Auth-Data-Item) and resync
 * (RAND || AUTS in SIP-Authorization) is left out when NULL.
 */
int test_swx_mar(test_ue_t *test_ue, const char *scheme, const char *anid,
        const char *context, const uint8_t *resync, test_swx_maa_t *maa);

int test_s6b_init(void);
void test_s6b_final(void);

/* S6b requests seen by the test AAA, in arrival order */
#define TEST_S6B_MAX_EVENTS 32
typedef struct test_s6b_event_s {
    char type;                  /* 'A': AAR, 'S': STR */
    char sid[128];              /* Session-Id */
} test_s6b_event_t;

void test_s6b_events_reset(void);
int test_s6b_events_get(test_s6b_event_t *events, int max);
int test_s6b_events_count(char type);

#ifdef __cplusplus
}
#endif

#endif /* TEST_FD_PATH_H */

