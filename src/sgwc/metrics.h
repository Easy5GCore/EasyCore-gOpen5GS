#ifndef SGWC_METRICS_H
#define SGWC_METRICS_H

#include "ogs-metrics.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sgwc_metric_type_global_s {
    SGWC_METR_GLOB_GAUGE_UES,
    SGWC_METR_GLOB_GAUGE_SESS,
    SGWC_METR_GLOB_GAUGE_BEARERS,
    SGWC_METR_GLOB_CTR_S11_CS_REQ,
    SGWC_METR_GLOB_CTR_S11_CS_FAIL,
    _SGWC_METR_GLOB_MAX,
} sgwc_metric_type_global_t;
extern ogs_metrics_inst_t *sgwc_metrics_inst_global[_SGWC_METR_GLOB_MAX];

int sgwc_metrics_init_inst_global(void);
int sgwc_metrics_free_inst_global(void);

static inline void sgwc_metrics_inst_global_set(sgwc_metric_type_global_t t, int val)
{ ogs_metrics_inst_set(sgwc_metrics_inst_global[t], val); }
static inline void sgwc_metrics_inst_global_add(sgwc_metric_type_global_t t, int val)
{ ogs_metrics_inst_add(sgwc_metrics_inst_global[t], val); }
static inline void sgwc_metrics_inst_global_inc(sgwc_metric_type_global_t t)
{ ogs_metrics_inst_inc(sgwc_metrics_inst_global[t]); }
static inline void sgwc_metrics_inst_global_dec(sgwc_metric_type_global_t t)
{ ogs_metrics_inst_dec(sgwc_metrics_inst_global[t]); }

void sgwc_metrics_init(void);
void sgwc_metrics_final(void);

#ifdef __cplusplus
}
#endif

#endif /* SGWC_METRICS_H */
