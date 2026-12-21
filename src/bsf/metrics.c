#include "ogs-app.h"
#include "context.h"

#include "metrics.h"

typedef struct bsf_metrics_spec_def_s {
    unsigned int type;
    const char *name;
    const char *description;
    int initial_val;
    unsigned int num_labels;
    const char **labels;
} bsf_metrics_spec_def_t;

/* Helper generic functions: */
static int bsf_metrics_init_inst(ogs_metrics_inst_t **inst,
        ogs_metrics_spec_t **specs, unsigned int len,
        unsigned int num_labels, const char **labels)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        inst[i] = ogs_metrics_inst_new(specs[i], num_labels, labels);
    return OGS_OK;
}

static int bsf_metrics_free_inst(ogs_metrics_inst_t **inst,
        unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        ogs_metrics_inst_free(inst[i]);
    memset(inst, 0, sizeof(inst[0]) * len);
    return OGS_OK;
}

static int bsf_metrics_init_spec(ogs_metrics_context_t *ctx,
        ogs_metrics_spec_t **dst, bsf_metrics_spec_def_t *src, unsigned int len)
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

/* GLOBAL */
ogs_metrics_spec_t *bsf_metrics_spec_global[_BSF_METR_GLOB_MAX];
ogs_metrics_inst_t *bsf_metrics_inst_global[_BSF_METR_GLOB_MAX];
bsf_metrics_spec_def_t bsf_metrics_spec_def_global[_BSF_METR_GLOB_MAX] = {
[BSF_METR_GLOB_BINDING_REG] = {
    .type = OGS_METRICS_METRIC_TYPE_COUNTER,
    .name = "fivegs_bsffunction_binding_registrations",
    .description = "Number of PCF binding registrations",
},
[BSF_METR_GLOB_BINDING_DEREG] = {
    .type = OGS_METRICS_METRIC_TYPE_COUNTER,
    .name = "fivegs_bsffunction_binding_deregistrations",
    .description = "Number of PCF binding deregistrations",
},
[BSF_METR_GLOB_DISCOVERY_REQ] = {
    .type = OGS_METRICS_METRIC_TYPE_COUNTER,
    .name = "fivegs_bsffunction_discovery_req",
    .description = "Number of PCF binding discovery (lookup) requests",
},
[BSF_METR_GLOB_DISCOVERY_NOTFOUND] = {
    .type = OGS_METRICS_METRIC_TYPE_COUNTER,
    .name = "fivegs_bsffunction_discovery_notfound",
    .description = "Number of PCF binding discovery requests with no match",
},
[BSF_METR_GLOB_ACTIVE_BINDINGS] = {
    .type = OGS_METRICS_METRIC_TYPE_GAUGE,
    .name = "fivegs_bsffunction_active_bindings",
    .description = "Active PCF bindings (sessions)",
},
};
int bsf_metrics_init_inst_global(void)
{
    return bsf_metrics_init_inst(bsf_metrics_inst_global,
            bsf_metrics_spec_global, _BSF_METR_GLOB_MAX, 0, NULL);
}
int bsf_metrics_free_inst_global(void)
{
    return bsf_metrics_free_inst(bsf_metrics_inst_global, _BSF_METR_GLOB_MAX);
}

void bsf_metrics_init(void)
{
    ogs_metrics_context_t *ctx = ogs_metrics_self();
    ogs_metrics_context_init();

    bsf_metrics_init_spec(ctx, bsf_metrics_spec_global,
            bsf_metrics_spec_def_global, _BSF_METR_GLOB_MAX);

    bsf_metrics_init_inst_global();
}

void bsf_metrics_final(void)
{
    ogs_metrics_context_final();
}
