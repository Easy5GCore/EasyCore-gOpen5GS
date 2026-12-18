/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef UPF_DATAPLANE_WORKER_H
#define UPF_DATAPLANE_WORKER_H

#include "../context.h"

/* All entry points in this header are control-thread only after startup. */
typedef void (*upf_native_exception_cb)(bool n3, const uint8_t *packet,
        unsigned int length, const ogs_sockaddr_t *peer);

/* Settle upf.performance.workers. OGS_OK or OGS_ERROR. */
int upf_native_resolve_workers(void);
int upf_native_tun_open(const char *name);
int upf_native_start(ogs_sock_t *const sockets[], ogs_pfcp_dev_t *dev,
        upf_native_exception_cb exception);
void upf_native_stop(void);
#if defined(__linux__)
/* Drain old work before mutating PFCP state and publish the replacement once
 * the owner has finished, including after a partially applied rejection. */
void upf_native_before_update(void);
void upf_native_after_update(void);
/* Between the two: wait until the workers' G-PDUs have left their transmit
 * queues, so an End Marker sent from the control thread cannot overtake
 * them on the wire. TS 29.281 clause 7.3.2. */
void upf_native_wait_transmitted(void);
#else
static inline void upf_native_before_update(void) {}
static inline void upf_native_after_update(void) {}
static inline void upf_native_wait_transmitted(void) {}
#endif

#endif
