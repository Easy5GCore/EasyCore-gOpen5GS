#include "ogs-app.h"
#include "context.h"

#include "metrics.h"

typedef struct sgwc_metrics_spec_def_s {
    unsigned int type;
    const char *name;
    const char *description;
    int initial_val;
    unsigned int num_labels;
    const char **labels;
} sgwc_metrics_spec_def_t;

static int sgwc_metrics_init_inst(ogs_metrics_inst_t **inst,
        ogs_metrics_spec_t **specs, unsigned int len,
        unsigned int num_labels, const char **labels)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        inst[i] = ogs_metrics_inst_new(specs[i], num_labels, labels);
    return OGS_OK;
}

static int sgwc_metrics_free_inst(ogs_metrics_inst_t **inst,
        unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        ogs_metrics_inst_free(inst[i]);
    memset(inst, 0, sizeof(inst[0]) * len);
    return OGS_OK;
}

static int sgwc_metrics_init_spec(ogs_metrics_context_t *ctx,
        ogs_metrics_spec_t **dst, sgwc_metrics_spec_def_t *src, unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++) {
        dst[i] = ogs_metrics_spec_new(ctx, src[i].type,
                src[i].name, src[i].description,
                src[i].initial_val, src[i].num_labels, src[i].labels,
                NULL);
    }
    return OGS_OK;
}

ogs_metrics_spec_t *sgwc_metrics_spec_global[_SGWC_METR_GLOB_MAX];
ogs_metrics_inst_t *sgwc_metrics_inst_global[_SGWC_METR_GLOB_MAX];
sgwc_metrics_spec_def_t sgwc_metrics_spec_def_global[_SGWC_METR_GLOB_MAX] = {
    [SGWC_METR_GLOB_GAUGE_UES] = {
        .type = OGS_METRICS_METRIC_TYPE_GAUGE,
        .name = "sgwc_ues",
        .description = "Number of active SGW-C UE contexts",
    },
    [SGWC_METR_GLOB_GAUGE_SESS] = {
        .type = OGS_METRICS_METRIC_TYPE_GAUGE,
        .name = "sgwc_sessions",
        .description = "Number of active SGW-C sessions",
    },
    [SGWC_METR_GLOB_GAUGE_BEARERS] = {
        .type = OGS_METRICS_METRIC_TYPE_GAUGE,
        .name = "sgwc_bearers",
        .description = "Number of active SGW-C bearers",
    },
    [SGWC_METR_GLOB_CTR_S11_CS_REQ] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "sgwc_s11_create_session_requests",
        .description = "Number of S11 Create Session Requests received",
    },
    [SGWC_METR_GLOB_CTR_S11_CS_FAIL] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "sgwc_s11_create_session_failures",
        .description = "Number of S11 Create Session Requests rejected by SGW-C",
    },
};
int sgwc_metrics_init_inst_global(void)
{
    return sgwc_metrics_init_inst(sgwc_metrics_inst_global,
            sgwc_metrics_spec_global, _SGWC_METR_GLOB_MAX, 0, NULL);
}
int sgwc_metrics_free_inst_global(void)
{
    return sgwc_metrics_free_inst(sgwc_metrics_inst_global, _SGWC_METR_GLOB_MAX);
}

void sgwc_metrics_init(void)
{
    ogs_metrics_context_t *ctx = ogs_metrics_self();
    ogs_metrics_context_init();

    sgwc_metrics_init_spec(ctx, sgwc_metrics_spec_global,
            sgwc_metrics_spec_def_global, _SGWC_METR_GLOB_MAX);

    sgwc_metrics_init_inst_global();
}

void sgwc_metrics_final(void)
{
    ogs_metrics_context_final();
}
