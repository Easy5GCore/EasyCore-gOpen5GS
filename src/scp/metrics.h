#ifndef SCP_METRICS_H
#define SCP_METRICS_H

#include "ogs-metrics.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum scp_metric_type_global_s {
    SCP_METR_GLOB_CTR_REQ_IN,
    SCP_METR_GLOB_CTR_REQ_FWD,
    SCP_METR_GLOB_CTR_DISC_SENT,
    SCP_METR_GLOB_CTR_ERRORS,
    _SCP_METR_GLOB_MAX,
} scp_metric_type_global_t;
extern ogs_metrics_inst_t *scp_metrics_inst_global[_SCP_METR_GLOB_MAX];

int scp_metrics_init_inst_global(void);
int scp_metrics_free_inst_global(void);

static inline void scp_metrics_inst_global_set(scp_metric_type_global_t t, int val)
{ ogs_metrics_inst_set(scp_metrics_inst_global[t], val); }
static inline void scp_metrics_inst_global_add(scp_metric_type_global_t t, int val)
{ ogs_metrics_inst_add(scp_metrics_inst_global[t], val); }
static inline void scp_metrics_inst_global_inc(scp_metric_type_global_t t)
{ ogs_metrics_inst_inc(scp_metrics_inst_global[t]); }
static inline void scp_metrics_inst_global_dec(scp_metric_type_global_t t)
{ ogs_metrics_inst_dec(scp_metrics_inst_global[t]); }

void scp_metrics_init(void);
void scp_metrics_final(void);

#ifdef __cplusplus
}
#endif

#endif /* SCP_METRICS_H */
