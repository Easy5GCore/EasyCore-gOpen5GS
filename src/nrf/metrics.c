#include "ogs-app.h"
#include "context.h"

#include "metrics.h"

typedef struct nrf_metrics_spec_def_s {
    unsigned int type;
    const char *name;
    const char *description;
    int initial_val;
    unsigned int num_labels;
    const char **labels;
} nrf_metrics_spec_def_t;

static int nrf_metrics_init_inst(ogs_metrics_inst_t **inst,
        ogs_metrics_spec_t **specs, unsigned int len,
        unsigned int num_labels, const char **labels)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        inst[i] = ogs_metrics_inst_new(specs[i], num_labels, labels);
    return OGS_OK;
}

static int nrf_metrics_free_inst(ogs_metrics_inst_t **inst,
        unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++)
        ogs_metrics_inst_free(inst[i]);
    memset(inst, 0, sizeof(inst[0]) * len);
    return OGS_OK;
}

static int nrf_metrics_init_spec(ogs_metrics_context_t *ctx,
        ogs_metrics_spec_t **dst, nrf_metrics_spec_def_t *src, unsigned int len)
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

ogs_metrics_spec_t *nrf_metrics_spec_global[_NRF_METR_GLOB_MAX];
ogs_metrics_inst_t *nrf_metrics_inst_global[_NRF_METR_GLOB_MAX];
nrf_metrics_spec_def_t nrf_metrics_spec_def_global[_NRF_METR_GLOB_MAX] = {
    [NRF_METR_GLOB_GAUGE_NF_INSTANCES] = {
        .type = OGS_METRICS_METRIC_TYPE_GAUGE,
        .name = "fivegs_nrffunction_nf_instances",
        .description = "Number of NF instances held by the NRF, excluding its own",
    },
    [NRF_METR_GLOB_CTR_NF_REGISTER] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_nrffunction_nfregistrations",
        .description = "Number of accepted NF registrations and registration refreshes",
    },
    [NRF_METR_GLOB_CTR_NF_DEREGISTER] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_nrffunction_nfderegistrations",
        .description = "Number of NF de-registrations",
    },
    [NRF_METR_GLOB_CTR_NF_DISCOVER] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_nrffunction_nfdiscoveryreq",
        .description = "Number of NF discovery requests",
    },
    [NRF_METR_GLOB_CTR_NF_SUBSCRIBE] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_nrffunction_nfsubscriptionreq",
        .description = "Number of NF status subscription requests",
    },
    [NRF_METR_GLOB_CTR_NF_UNSUBSCRIBE] = {
        .type = OGS_METRICS_METRIC_TYPE_COUNTER,
        .name = "fivegs_nrffunction_nfunsubscriptionreq",
        .description = "Number of NF status unsubscription requests",
    },
};
int nrf_metrics_init_inst_global(void)
{
    return nrf_metrics_init_inst(nrf_metrics_inst_global,
            nrf_metrics_spec_global, _NRF_METR_GLOB_MAX, 0, NULL);
}
int nrf_metrics_free_inst_global(void)
{
    return nrf_metrics_free_inst(nrf_metrics_inst_global, _NRF_METR_GLOB_MAX);
}

void nrf_metrics_nf_instances_refresh(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    int count = 0;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        if (nf_instance != ogs_sbi_self()->nf_instance)
            count++;

    nrf_metrics_inst_global_set(NRF_METR_GLOB_GAUGE_NF_INSTANCES, count);
}

void nrf_metrics_init(void)
{
    ogs_metrics_context_t *ctx = ogs_metrics_self();
    ogs_metrics_context_init();

    nrf_metrics_init_spec(ctx, nrf_metrics_spec_global,
            nrf_metrics_spec_def_global, _NRF_METR_GLOB_MAX);

    nrf_metrics_init_inst_global();
}

void nrf_metrics_final(void)
{
    ogs_metrics_context_final();
}
