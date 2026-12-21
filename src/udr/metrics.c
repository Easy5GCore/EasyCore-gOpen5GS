#include "ogs-app.h"
#include "context.h"

#include "metrics.h"

typedef struct udr_metrics_spec_def_s {
    unsigned int type;
    const char *name;
    const char *description;
    int initial_val;
    unsigned int num_labels;
    const char **labels;
} udr_metrics_spec_def_t;

/* Helper generic functions: */
static int udr_metrics_init_inst(ogs_metrics_inst_t **inst,
        ogs_metrics_spec_t **specs, unsigned int len,
        unsigned int num_labels, const char **labels)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        inst[i] = ogs_metrics_inst_new(specs[i], num_labels, labels);
    return OGS_OK;
}

static int udr_metrics_free_inst(ogs_metrics_inst_t **inst,
        unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        ogs_metrics_inst_free(inst[i]);
    memset(inst, 0, sizeof(inst[0]) * len);
    return OGS_OK;
}

static int udr_metrics_init_spec(ogs_metrics_context_t *ctx,
        ogs_metrics_spec_t **dst, udr_metrics_spec_def_t *src, unsigned int len)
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
#define UDR_GLOB_CTR_ENTRY(_id, _name, _desc) \
    [_id] = { \
        .type = OGS_METRICS_METRIC_TYPE_COUNTER, \
        .name = _name, \
        .description = _desc, \
    },
#define UDR_GLOB_GAUGE_ENTRY(_id, _name, _desc) \
    [_id] = { \
        .type = OGS_METRICS_METRIC_TYPE_GAUGE, \
        .name = _name, \
        .description = _desc, \
    },
ogs_metrics_spec_t *udr_metrics_spec_global[_UDR_METR_GLOB_MAX];
ogs_metrics_inst_t *udr_metrics_inst_global[_UDR_METR_GLOB_MAX];
udr_metrics_spec_def_t udr_metrics_spec_def_global[_UDR_METR_GLOB_MAX] = {
UDR_GLOB_CTR_ENTRY(
    UDR_METR_CTR_AUTH_DATA_REQ,
    "fivegs_udrfunction_authdata_req",
    "Number of authentication-data queries")
UDR_GLOB_CTR_ENTRY(
    UDR_METR_CTR_CONTEXT_DATA_REQ,
    "fivegs_udrfunction_contextdata_req",
    "Number of context-data queries")
UDR_GLOB_CTR_ENTRY(
    UDR_METR_CTR_SUBS_DATA_REQ,
    "fivegs_udrfunction_subsdata_req",
    "Number of subscription-data queries")
UDR_GLOB_CTR_ENTRY(
    UDR_METR_CTR_POLICY_DATA_REQ,
    "fivegs_udrfunction_policydata_req",
    "Number of policy-data queries")
UDR_GLOB_CTR_ENTRY(
    UDR_METR_CTR_DB_NOTFOUND,
    "fivegs_udrfunction_db_notfound",
    "Number of DB lookups that did not find the subscriber")
};
int udr_metrics_init_inst_global(void)
{
    return udr_metrics_init_inst(udr_metrics_inst_global,
            udr_metrics_spec_global, _UDR_METR_GLOB_MAX, 0, NULL);
}
int udr_metrics_free_inst_global(void)
{
    return udr_metrics_free_inst(udr_metrics_inst_global, _UDR_METR_GLOB_MAX);
}

void udr_metrics_init(void)
{
    ogs_metrics_context_t *ctx = ogs_metrics_self();
    ogs_metrics_context_init();

    udr_metrics_init_spec(ctx, udr_metrics_spec_global,
            udr_metrics_spec_def_global, _UDR_METR_GLOB_MAX);

    udr_metrics_init_inst_global();
}

void udr_metrics_final(void)
{
    ogs_metrics_context_final();
}
