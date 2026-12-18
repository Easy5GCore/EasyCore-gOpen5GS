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

#endif
