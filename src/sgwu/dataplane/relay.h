/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef SGWU_DATAPLANE_RELAY_H
#define SGWU_DATAPLANE_RELAY_H

#include "../context.h"

/* All entry points are control-thread only after startup. The exception
 * callback hands a packet to the reference GTP-U path in arrival order. */
typedef void (*sgwu_native_exception_cb)(const uint8_t *packet,
        unsigned int length, const ogs_sockaddr_t *peer);

#if defined(__linux__)
/* Settle sgwu.performance.workers. OGS_OK or OGS_ERROR. */
int sgwu_native_resolve_workers(void);
int sgwu_native_start(ogs_sock_t *const sockets[], ogs_sock_t *control,
        sgwu_native_exception_cb exception);
void sgwu_native_stop(void);
/* Drain old work before mutating PFCP state and publish the replacement once
 * the owner has finished, including after a partially applied rejection. */
void sgwu_native_before_update(void);
void sgwu_native_after_update(void);
/* Between the two: wait until the workers' G-PDUs have left their transmit
 * queues, so an End Marker sent from the control thread cannot overtake
 * them on the wire. TS 29.281 clause 7.3.2. */
void sgwu_native_wait_transmitted(void);
/* Relay an encapsulated End Marker received from the PGW-U once the
 * workers have relayed the G-PDUs queued ahead of it. Takes pkbuf. */
void sgwu_native_hold_end_marker(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *pkbuf);
#else
static inline void sgwu_native_before_update(void) {}
static inline void sgwu_native_after_update(void) {}
static inline void sgwu_native_wait_transmitted(void) {}
static inline void sgwu_native_hold_end_marker(ogs_pfcp_pdr_t *pdr,
        ogs_pkbuf_t *pkbuf)
{
    ogs_pfcp_send_gtpu(pdr, pkbuf);
}
#endif

#endif
