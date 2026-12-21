/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "glbx-dataplane.h"
#include "core/abts.h"

abts_suite *test_dataplane_io_config(abts_suite *suite);

static const glbx_dp_io_options_t sgwu_options = {
    .name = "SGW-U",
    .socket_batches = false,
};

static const glbx_dp_io_options_t upf_options = {
    .name = "UPF",
    .socket_batches = true,
};

/* Parse the performance mapping in text into io. */
static int parse(abts_case *tc, const char *text,
        const glbx_dp_io_options_t *options, glbx_dp_io_config_t *io)
{
    yaml_parser_t parser;
    yaml_document_t document;
    ogs_yaml_iter_t root;
    int rv = OGS_ERROR;

    glbx_dp_io_config_init(io);
    ABTS_TRUE(tc, yaml_parser_initialize(&parser));
    yaml_parser_set_input_string(&parser, (const unsigned char *)text,
            strlen(text));
    if (!yaml_parser_load(&parser, &document)) {
        yaml_parser_delete(&parser);
        ABTS_FAIL(tc, "Cannot load the test YAML");
        return OGS_ERROR;
    }
    yaml_parser_delete(&parser);
    ogs_yaml_iter_init(&root, &document);
    if (ogs_yaml_iter_next(&root))
        rv = glbx_dp_io_config_parse(io, &root, options);
    yaml_document_delete(&document);
    return rv;
}

static void test_defaults(abts_case *tc, void *data)
{
    glbx_dp_io_config_t io;

    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc, "performance: {backend: socket}",
                &sgwu_options, &io));
    ABTS_TRUE(tc, !io.native);
    ABTS_INT_EQUAL(tc, 1, io.receive_batch);
    ABTS_INT_EQUAL(tc, 1, io.transmit_batch);
    ABTS_INT_EQUAL(tc, 0, io.workers);
    ABTS_INT_EQUAL(tc, 0, io.transmit_wait_us);

    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc, "performance: {backend: native}",
                &sgwu_options, &io));
    ABTS_TRUE(tc, io.native);
    ABTS_INT_EQUAL(tc, GLBX_DP_NATIVE_BATCH, io.receive_batch);
    ABTS_INT_EQUAL(tc, GLBX_DP_NATIVE_BATCH, io.transmit_batch);
    ABTS_INT_EQUAL(tc, GLBX_DP_TRANSMIT_WAIT_USEC, io.transmit_wait_us);
    ABTS_INT_EQUAL(tc, 0, io.workers);
    ABTS_INT_EQUAL(tc, 0, io.affinity_count);
}

/* Native workers wait for send buffer space unless told not to. */
static void test_transmit_wait(abts_case *tc, void *data)
{
    glbx_dp_io_config_t io;

    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc,
                "performance: {backend: native, transmit_wait_us: 0}",
                &sgwu_options, &io));
    ABTS_INT_EQUAL(tc, 0, io.transmit_wait_us);
    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc,
                "performance: {backend: native, transmit_wait_us: 100000}",
                &upf_options, &io));
    ABTS_INT_EQUAL(tc, GLBX_DP_MAX_TRANSMIT_WAIT_USEC, io.transmit_wait_us);
    /* The socket backend never waits. */
    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc,
                "performance: {backend: socket, transmit_wait_us: 500}",
                &upf_options, &io));
    ABTS_INT_EQUAL(tc, 0, io.transmit_wait_us);
}

static void test_native(abts_case *tc, void *data)
{
    glbx_dp_io_config_t io;

    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc,
                "performance: {backend: native, workers: 4, "
                "cpu_affinity: [12, 13, 14, 15], receive_batch: 8, "
                "transmit_batch: 32, receive_buffer: 4194304}",
                &sgwu_options, &io));
    ABTS_TRUE(tc, io.native);
    ABTS_INT_EQUAL(tc, 4, io.workers);
    ABTS_INT_EQUAL(tc, 4, io.affinity_count);
    ABTS_INT_EQUAL(tc, 15, io.cpu_affinity[3]);
    ABTS_INT_EQUAL(tc, 8, io.receive_batch);
    ABTS_INT_EQUAL(tc, 32, io.transmit_batch);
    ABTS_INT_EQUAL(tc, 4194304, io.receive_buffer);
    ABTS_INT_EQUAL(tc, 0, io.transmit_buffer);

    /* An affinity list alone sets the worker count later. */
    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc,
                "performance: {backend: native, cpu_affinity: [2, 3]}",
                &sgwu_options, &io));
    ABTS_INT_EQUAL(tc, 0, io.workers);
    ABTS_INT_EQUAL(tc, 2, io.affinity_count);
}

/* Changing backend alone switches a native configuration to sockets. */
static void test_socket_ignores_native(abts_case *tc, void *data)
{
    const char *text =
        "performance: {backend: socket, workers: 4, "
        "cpu_affinity: [12, 13, 14, 15], receive_batch: 16, "
        "transmit_batch: 16, receive_buffer: 0, transmit_buffer: 65536}";
    glbx_dp_io_config_t io;

    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc, text, &sgwu_options, &io));
    ABTS_TRUE(tc, !io.native);
    ABTS_INT_EQUAL(tc, 0, io.workers);
    ABTS_INT_EQUAL(tc, 0, io.affinity_count);
    ABTS_INT_EQUAL(tc, 1, io.receive_batch);
    ABTS_INT_EQUAL(tc, 1, io.transmit_batch);
    ABTS_INT_EQUAL(tc, 65536, io.transmit_buffer);

    /* The UPF socket backend batches too. */
    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc, text, &upf_options, &io));
    ABTS_TRUE(tc, !io.native);
    ABTS_INT_EQUAL(tc, 0, io.workers);
    ABTS_INT_EQUAL(tc, 0, io.affinity_count);
    ABTS_INT_EQUAL(tc, 16, io.receive_batch);
    ABTS_INT_EQUAL(tc, 16, io.transmit_batch);

    /* Ignored settings are still checked. */
    ABTS_INT_EQUAL(tc, OGS_ERROR, parse(tc,
                "performance: {backend: socket, workers: 0}",
                &sgwu_options, &io));
}

static void test_invalid(abts_case *tc, void *data)
{
    static const char *const texts[] = {
        "performance: {backend: kernel}",
        "performance: {backend: native, backend: socket}",
        "performance: {receive_batch: 8, receive_batch: 8}",
        "performance: {receive_batch: 0}",
        "performance: {transmit_batch: 33}",
        "performance: {transmit_wait_us: 100001}",
        "performance: {transmit_wait_us: 1, transmit_wait_us: 1}",
        "performance: {receive_buffer: 16777217}",
        "performance: {workers: 33}",
        "performance: {workers: -1}",
        "performance: {workers: 4x}",
        "performance: {cpu_affinity: []}",
        "performance: {cpu_affinity: [1, 1]}",
        "performance: {cpu_affinity: [1024]}",
        "performance: {cpu_affinity: 3}",
        "performance: {backend: native, workers: 2, cpu_affinity: [1, 2, 3]}",
        "performance: {n6_steering: fixed}",
        "performance: [backend]",
    };
    glbx_dp_io_config_t io;
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(texts); i++) {
        if (parse(tc, texts[i], &sgwu_options, &io) != OGS_ERROR) {
            char message[256];

            ogs_snprintf(message, sizeof(message), "Accepted %s", texts[i]);
            ABTS_FAIL(tc, message);
        }
    }
}

struct own_key {
    unsigned int calls;
    char value[16];
};

static int take_own_key(const char *key, const char *value, void *data)
{
    struct own_key *seen = data;

    if (strcmp(key, "n6_steering"))
        return OGS_ERROR;
    seen->calls++;
    ogs_cpystrn(seen->value, value, sizeof(seen->value));
    return OGS_OK;
}

static void test_own_key(abts_case *tc, void *data)
{
    struct own_key seen = { 0, "" };
    glbx_dp_io_options_t options = upf_options;
    glbx_dp_io_config_t io;

    options.own_key = take_own_key;
    options.data = &seen;
    ABTS_INT_EQUAL(tc, OGS_OK, parse(tc,
                "performance: {backend: native, n6_steering: kernel}",
                &options, &io));
    ABTS_INT_EQUAL(tc, 1, seen.calls);
    ABTS_STR_EQUAL(tc, "kernel", seen.value);
    ABTS_INT_EQUAL(tc, OGS_ERROR, parse(tc,
                "performance: {backend: native, n6: kernel}", &options, &io));
}

abts_suite *test_dataplane_io_config(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_defaults, NULL);
    abts_run_test(suite, test_native, NULL);
    abts_run_test(suite, test_transmit_wait, NULL);
    abts_run_test(suite, test_socket_ignores_native, NULL);
    abts_run_test(suite, test_invalid, NULL);
    abts_run_test(suite, test_own_key, NULL);

    return suite;
}
