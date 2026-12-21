#include "ogs-app.h"
#include "context.h"

#include "metrics.h"

typedef struct udm_metrics_spec_def_s {
    unsigned int type;
    const char *name;
    const char *description;
    int initial_val;
    unsigned int num_labels;
    const char **labels;
} udm_metrics_spec_def_t;

/* Helper generic functions: */
static int udm_metrics_init_inst(ogs_metrics_inst_t **inst,
        ogs_metrics_spec_t **specs, unsigned int len,
        unsigned int num_labels, const char **labels)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        inst[i] = ogs_metrics_inst_new(specs[i], num_labels, labels);
    return OGS_OK;
}

static int udm_metrics_free_inst(ogs_metrics_inst_t **inst,
        unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        ogs_metrics_inst_free(inst[i]);
    memset(inst, 0, sizeof(inst[0]) * len);
    return OGS_OK;
}

static int udm_metrics_init_spec(ogs_metrics_context_t *ctx,
        ogs_metrics_spec_t **dst, udm_metrics_spec_def_t *src, unsigned int len)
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
#define UDM_GLOB_CTR_ENTRY(_id, _name, _desc) \
    [_id] = { \
        .type = OGS_METRICS_METRIC_TYPE_COUNTER, \
        .name = _name, \
        .description = _desc, \
    },
#define UDM_GLOB_GAUGE_ENTRY(_id, _name, _desc) \
    [_id] = { \
        .type = OGS_METRICS_METRIC_TYPE_GAUGE, \
        .name = _name, \
        .description = _desc, \
    },
ogs_metrics_spec_t *udm_metrics_spec_global[_UDM_METR_GLOB_MAX];
ogs_metrics_inst_t *udm_metrics_inst_global[_UDM_METR_GLOB_MAX];
udm_metrics_spec_def_t udm_metrics_spec_def_global[_UDM_METR_GLOB_MAX] = {
UDM_GLOB_CTR_ENTRY(
    UDM_METR_CTR_UEAU_GET_REQ,
    "fivegs_udmfunction_ueau_get_req",
    "Number of authentication-info (generate auth data) requests")
UDM_GLOB_CTR_ENTRY(
    UDM_METR_CTR_UEAU_GET_FAIL,
    "fivegs_udmfunction_ueau_get_fail",
    "Number of failed authentication-info requests")
UDM_GLOB_CTR_ENTRY(
    UDM_METR_CTR_UECM_AMF_REG_REQ,
    "fivegs_udmfunction_uecm_amfreg_req",
    "Number of AMF registration (Nudm_UECM) requests")
UDM_GLOB_CTR_ENTRY(
    UDM_METR_CTR_UECM_AMF_REG_FAIL,
    "fivegs_udmfunction_uecm_amfreg_fail",
    "Number of failed AMF registration requests")
UDM_GLOB_CTR_ENTRY(
    UDM_METR_CTR_SDM_GET_REQ,
    "fivegs_udmfunction_sdm_get_req",
    "Number of SDM subscription data get requests")
UDM_GLOB_GAUGE_ENTRY(
    UDM_METR_GAUGE_UE_CONTEXTS,
    "fivegs_udmfunction_ue_contexts",
    "Active UDM UE contexts")
UDM_GLOB_GAUGE_ENTRY(
    UDM_METR_GAUGE_SESSIONS,
    "fivegs_udmfunction_sessions",
    "Active UDM sessions")
};
int udm_metrics_init_inst_global(void)
{
    return udm_metrics_init_inst(udm_metrics_inst_global,
            udm_metrics_spec_global, _UDM_METR_GLOB_MAX, 0, NULL);
}
int udm_metrics_free_inst_global(void)
{
    return udm_metrics_free_inst(udm_metrics_inst_global, _UDM_METR_GLOB_MAX);
}

void udm_metrics_init(void)
{
    ogs_metrics_context_t *ctx = ogs_metrics_self();
    ogs_metrics_context_init();

    udm_metrics_init_spec(ctx, udm_metrics_spec_global,
            udm_metrics_spec_def_global, _UDM_METR_GLOB_MAX);

    udm_metrics_init_inst_global();
}

void udm_metrics_final(void)
{
    ogs_metrics_context_final();
}
