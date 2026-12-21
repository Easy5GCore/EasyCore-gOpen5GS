/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(GLBX_DP_INSIDE) && !defined(GLBX_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef GLBX_DATAPLANE_LIMITS_H
#define GLBX_DATAPLANE_LIMITS_H

/* Keeps data written by different threads on separate cache lines. */
#define GLBX_DP_CACHE_LINE 64

/* Worker threads, and so worker sockets in a group, per daemon. */
#define GLBX_DP_MAX_WORKERS 32

/* Datagrams per receive or transmit system call: the most allowed, and
 * what the native backend uses when the configuration does not say. */
#define GLBX_DP_MAX_BATCH 32
#define GLBX_DP_NATIVE_BATCH 16

/* The largest socket buffer a configuration may request, in bytes. */
#define GLBX_DP_MAX_SOCKET_BUFFER (16U * 1024 * 1024)

/* How long, in microseconds, a native worker waits for send buffer space
 * per transmit call by default, and the most a configuration may set. */
#define GLBX_DP_TRANSMIT_WAIT_USEC 2000
#define GLBX_DP_MAX_TRANSMIT_WAIT_USEC 100000

/* The highest CPU number cpu_affinity accepts: glibc's CPU_SETSIZE - 1. */
#define GLBX_DP_MAX_CPU 1023

#endif
