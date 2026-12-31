/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef ECG_DATAPLANE_H
#define ECG_DATAPLANE_H

/* Native forwarding helpers shared by the UPF and SGW-U. */
#define ECG_DP_INSIDE

#include "dataplane-limits.h"
#include "io-config.h"
#include "pfcp-rules.h"
#include "pool.h"
#include "ring.h"
#include "socket-group.h"
#include "table-index.h"

#undef ECG_DP_INSIDE

#endif
