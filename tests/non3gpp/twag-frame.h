/*
 * Copyright (C) 2026 by Open5GS contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/*
 * GTPv2-C frames of a TWAG (trusted WLAN access gateway, Hotspot 2.0; the
 * Go encoder of vectorcore-twag, createSessionPayload() and DeleteSession()
 * in internal/gtp/gtp.go), captured from that encoder for IMSI
 * 999701032548691, APN internet, TWAN GTP-C/GTP-U address 127.0.0.60,
 * TEIDs 0x11 (S2a TWAN GTP-C) and 0x12 (S2a TWAN GTP-U):
 *
 *   IMSI, Recovery 0, APN, Serving Network, RAT type WLAN,
 *   Sender F-TEID (instance 0, type 35 S2a TWAN GTP-C), Selection Mode,
 *   PDN Type, PAA IPv4 0.0.0.0, Maximum APN Restriction, APN-AMBR 0/0,
 *   Charging Characteristics, Bearer Context (EBI 5, F-TEID instance 6
 *   type 34 S2a-U TWAN, Bearer QoS QCI 9), MSISDN.
 *
 * The Delete Session Request carries the Linked EBI 5 alone. Tests patch
 * the IMSI, APN, Recovery, TEIDs and addresses with
 * test_twag_csr_payload().
 */

#ifndef TEST_TWAG_FRAME_H
#define TEST_TWAG_FRAME_H

#include "ogs-gtp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TEST_TWAG_IPV4          "127.0.0.60"
#define TEST_TWAG_IMSI          "999701032548691"

/* Whole frames, GTPv2-C header included */
#define TEST_TWAG_CSR_HEX \
    "482000a300000000000101000100080099791030528496f103000100004700090008" \
    "696e7465726e657453000300990970520001000357000900a3000000117f00003c80" \
    "0001000063000100014f00050001000000007f000100004800080000000000000000" \
    "005f00020008005d002c00490001000557000906a2000000127f00003c5000160000" \
    "0900000000000000000000000000000000000000004c000600280121436587"
#define TEST_TWAG_DSR_HEX \
    "4824000d01020304000102004900010005"

#define TEST_GTP2_HEADER_LEN    12  /* with TEID */
#define TEST_GTP2_IE_HDR_LEN    4

/*
 * The value of the first IE of that type and instance among the IEs of
 * buf (len octets: a message body or a grouped IE's value), the way the
 * TWAG reads a Create Session Response. NULL if none.
 */
static inline uint8_t *test_gtp2_ie_find(uint8_t *buf, int len,
        uint8_t type, uint8_t instance, int *ie_len)
{
    int pos = 0;

    while (pos + TEST_GTP2_IE_HDR_LEN <= len) {
        int l = (buf[pos+1] << 8) | buf[pos+2];
        if (pos + TEST_GTP2_IE_HDR_LEN + l > len)
            return NULL;
        if (buf[pos] == type && (buf[pos+3] & 0x0f) == instance) {
            if (ie_len)
                *ie_len = l;
            return buf + pos + TEST_GTP2_IE_HDR_LEN;
        }
        pos += TEST_GTP2_IE_HDR_LEN + l;
    }

    return NULL;
}

/* Interface type, TEID and IPv4 address of an F-TEID value */
static inline bool test_gtp2_f_teid_read(uint8_t *v, int len,
        uint8_t *interface_type, uint32_t *teid, uint32_t *ipv4)
{
    if (!v || len < 5)
        return false;
    *interface_type = v[0] & 0x3f;
    *teid = ((uint32_t)v[1] << 24) | (v[2] << 16) | (v[3] << 8) | v[4];
    *ipv4 = 0;
    if ((v[0] & 0x80) && len >= 9)
        memcpy(ipv4, v + 5, OGS_IPV4_LEN);
    return true;
}

static inline void test_gtp2_f_teid_patch(uint8_t *v,
        uint32_t teid, const char *ipv4)
{
    v[1] = teid >> 24;
    v[2] = teid >> 16;
    v[3] = teid >> 8;
    v[4] = teid;
    ogs_assert(v[0] & 0x80);
    ogs_assert(1 == inet_pton(AF_INET, ipv4, v + 5));
}

/*
 * The TWAG's Create Session Request body (without the header) for imsi and
 * apn (NULL: the frame's own), with its Recovery, TEIDs and TWAN address.
 * Returns the length.
 */
static inline int test_twag_csr_payload(uint8_t *out, int out_len,
        const char *imsi, const char *apn, uint8_t recovery,
        uint32_t c_teid, uint32_t u_teid, const char *ipv4)
{
    uint8_t frame[256];
    uint8_t *body = frame + TEST_GTP2_HEADER_LEN;
    uint8_t *v = NULL;
    int len, body_len, l, pos, n, imsi_len = 0;

    len = strlen(TEST_TWAG_CSR_HEX) / 2;
    ogs_assert(len <= (int)sizeof(frame));
    ogs_ascii_to_hex((char *)TEST_TWAG_CSR_HEX,
            strlen(TEST_TWAG_CSR_HEX), frame, sizeof(frame));
    body_len = len - TEST_GTP2_HEADER_LEN;

    /* The IEs in their order, the APN re-encoded */
    pos = n = 0;
    while (pos + TEST_GTP2_IE_HDR_LEN <= body_len) {
        l = (body[pos+1] << 8) | body[pos+2];
        ogs_assert(pos + TEST_GTP2_IE_HDR_LEN + l <= body_len);
        if (body[pos] == OGS_GTP2_APN_TYPE && apn) {
            char fqdn[OGS_MAX_APN_LEN+1];
            int fqdn_len = ogs_fqdn_build(fqdn, apn, strlen(apn));

            ogs_assert(n + TEST_GTP2_IE_HDR_LEN + fqdn_len <= out_len);
            out[n] = OGS_GTP2_APN_TYPE;
            out[n+1] = fqdn_len >> 8;
            out[n+2] = fqdn_len;
            out[n+3] = body[pos+3];
            memcpy(out + n + TEST_GTP2_IE_HDR_LEN, fqdn, fqdn_len);
            n += TEST_GTP2_IE_HDR_LEN + fqdn_len;
        } else {
            ogs_assert(n + TEST_GTP2_IE_HDR_LEN + l <= out_len);
            memcpy(out + n, body + pos, TEST_GTP2_IE_HDR_LEN + l);
            n += TEST_GTP2_IE_HDR_LEN + l;
        }
        pos += TEST_GTP2_IE_HDR_LEN + l;
    }

    v = test_gtp2_ie_find(out, n, OGS_GTP2_IMSI_TYPE, 0, &l);
    ogs_assert(v);
    ogs_assert(strlen(imsi) == strlen(TEST_TWAG_IMSI));
    ogs_bcd_to_buffer(imsi, v, &imsi_len);
    ogs_assert(imsi_len == l);

    v = test_gtp2_ie_find(out, n, OGS_GTP2_RECOVERY_TYPE, 0, &l);
    ogs_assert(v && l == 1);
    v[0] = recovery;

    v = test_gtp2_ie_find(out, n, OGS_GTP2_F_TEID_TYPE, 0, &l);
    ogs_assert(v && l == 9);
    test_gtp2_f_teid_patch(v, c_teid, ipv4);

    v = test_gtp2_ie_find(out, n, OGS_GTP2_BEARER_CONTEXT_TYPE, 0, &l);
    ogs_assert(v);
    v = test_gtp2_ie_find(v, l, OGS_GTP2_F_TEID_TYPE, 6, &l);
    ogs_assert(v && l == 9);
    test_gtp2_f_teid_patch(v, u_teid, ipv4);

    return n;
}

#ifdef __cplusplus
}
#endif

#endif /* TEST_TWAG_FRAME_H */
