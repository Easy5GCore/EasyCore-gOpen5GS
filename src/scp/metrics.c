#include "ogs-app.h"
#include "context.h"

#include "metrics.h"

typedef struct scp_metrics_spec_def_s {
    unsigned int type;
    const char *name;
    const char *description;
    int initial_val;
    unsigned int num_labels;
    const char **labels;
} scp_metrics_spec_def_t;

static int scp_metrics_init_inst(ogs_metrics_inst_t **inst,
        ogs_metrics_spec_t **specs, unsigned int len,
        unsigned int num_labels, const char **labels)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        inst[i] = ogs_metrics_inst_new(specs[i], num_labels, labels);
    return OGS_OK;
}

static int scp_metrics_free_inst(ogs_metrics_inst_t **inst,
        unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        ogs_metrics_inst_free(inst[i]);
    memset(inst, 0, sizeof(inst[0]) * len);
    return OGS_OK;
}

static int scp_metrics_init_spec(ogs_metrics_context_t *ctx,
        ogs_metrics_spec_t **dst, scp_metrics_spec_def_t *src, unsigned int len)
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

ogs_metrics_spec_t *scp_metrics_spec_global[_SCP_METR_GLOB_MAX];
ogs_metrics_inst_t *scp_metrics_inst_global[_SCP_METR_GLOB_MAX];
scp_metrics_spec_def_t scp_metrics_spec_def_global[_SCP_METR_GLOB_MAX] = {
    [SCP_METR_GLOB_CTR_REQ_IN] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_scpfunction_requestsreceived",
        .description = "Number of SBI requests received by the SCP",
    },
    [SCP_METR_GLOB_CTR_REQ_FWD] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_scpfunction_requestsforwarded",
        .description = "Number of SBI requests forwarded to a target NF or next SCP",
    },
    [SCP_METR_GLOB_CTR_DISC_SENT] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_scpfunction_discoveriessent",
        .description = "Number of NF discovery requests sent to the NRF",
    },
    [SCP_METR_GLOB_CTR_ERRORS] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_scpfunction_errors",
        .description = "Number of SCP send failures and failed downstream responses",
    },
};
int scp_metrics_init_inst_global(void)
{
    return scp_metrics_init_inst(scp_metrics_inst_global,
            scp_metrics_spec_global, _SCP_METR_GLOB_MAX, 0, NULL);
}
int scp_metrics_free_inst_global(void)
{
    return scp_metrics_free_inst(scp_metrics_inst_global, _SCP_METR_GLOB_MAX);
}

void scp_metrics_init(void)
{
    ogs_metrics_context_t *ctx = ogs_metrics_self();
    ogs_metrics_context_init();

    scp_metrics_init_spec(ctx, scp_metrics_spec_global,
            scp_metrics_spec_def_global, _SCP_METR_GLOB_MAX);

    scp_metrics_init_inst_global();
}

void scp_metrics_final(void)
{
    ogs_metrics_context_final();
}
