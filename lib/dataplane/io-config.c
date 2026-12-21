/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "io-config.h"

#include <stddef.h>

/* The settings glbx_dp_io_config_parse() has seen, to refuse repeats. */
enum {
    SEEN_BACKEND = 1U << 0,
    SEEN_RECEIVE_BATCH = 1U << 1,
    SEEN_TRANSMIT_BATCH = 1U << 2,
    SEEN_RECEIVE_BUFFER = 1U << 3,
    SEEN_TRANSMIT_BUFFER = 1U << 4,
    SEEN_WORKERS = 1U << 5,
    SEEN_CPU_AFFINITY = 1U << 6,
    SEEN_TRANSMIT_WAIT = 1U << 7,
};

static const struct number_setting {
    const char *key;
    unsigned int seen;
    unsigned int minimum, maximum;
    size_t offset;
} number_settings[] = {
    { "receive_batch", SEEN_RECEIVE_BATCH, 1, GLBX_DP_MAX_BATCH,
        offsetof(glbx_dp_io_config_t, receive_batch) },
    { "transmit_batch", SEEN_TRANSMIT_BATCH, 1, GLBX_DP_MAX_BATCH,
        offsetof(glbx_dp_io_config_t, transmit_batch) },
    { "receive_buffer", SEEN_RECEIVE_BUFFER, 0, GLBX_DP_MAX_SOCKET_BUFFER,
        offsetof(glbx_dp_io_config_t, receive_buffer) },
    { "transmit_buffer", SEEN_TRANSMIT_BUFFER, 0, GLBX_DP_MAX_SOCKET_BUFFER,
        offsetof(glbx_dp_io_config_t, transmit_buffer) },
    { "workers", SEEN_WORKERS, 1, GLBX_DP_MAX_WORKERS,
        offsetof(glbx_dp_io_config_t, workers) },
    { "transmit_wait_us", SEEN_TRANSMIT_WAIT, 0,
        GLBX_DP_MAX_TRANSMIT_WAIT_USEC,
        offsetof(glbx_dp_io_config_t, transmit_wait_us) },
};

void glbx_dp_io_config_init(glbx_dp_io_config_t *io)
{
    memset(io, 0, sizeof(*io));
    io->receive_batch = 1;
    io->transmit_batch = 1;
}

/* A plain decimal number from minimum to maximum. */
static bool parse_number(const char *input, unsigned int minimum,
        unsigned int maximum, unsigned int *number)
{
    unsigned long value;

    if (!input || !*input || input[strspn(input, "0123456789")])
        return false;
    errno = 0;
    value = strtoul(input, NULL, 10);
    if (errno || value < minimum || value > maximum)
        return false;
    *number = (unsigned int)value;
    return true;
}

/* A list of distinct CPU numbers, one per worker. */
static bool parse_affinity(glbx_dp_io_config_t *io, ogs_yaml_iter_t *item)
{
    ogs_yaml_iter_t list;

    ogs_yaml_iter_recurse(item, &list);
    if (ogs_yaml_iter_type(&list) != YAML_SEQUENCE_NODE)
        return false;
    while (ogs_yaml_iter_next(&list)) {
        unsigned int cpu, i;

        if (!ogs_yaml_iter_has_value(&list) ||
                io->affinity_count == GLBX_DP_MAX_WORKERS ||
                !parse_number(ogs_yaml_iter_value(&list), 0, GLBX_DP_MAX_CPU,
                    &cpu))
            return false;
        for (i = 0; i < io->affinity_count; i++) {
            if (io->cpu_affinity[i] == cpu)
                return false;
        }
        io->cpu_affinity[io->affinity_count++] = cpu;
    }
    return io->affinity_count > 0;
}

static const struct number_setting *find_number_setting(const char *key)
{
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(number_settings); i++) {
        if (!strcmp(key, number_settings[i].key))
            return &number_settings[i];
    }
    return NULL;
}

/* Settle what the backend uses once every key has been read. */
static int settle(glbx_dp_io_config_t *io, unsigned int seen,
        const glbx_dp_io_options_t *options)
{
    unsigned int native_only =
        SEEN_WORKERS | SEEN_CPU_AFFINITY | SEEN_TRANSMIT_WAIT;

    if (!options->socket_batches)
        native_only |= SEEN_RECEIVE_BATCH | SEEN_TRANSMIT_BATCH;
    if (!io->native) {
        if (seen & native_only)
            ogs_warn("The %s socket backend ignores the native settings %s",
                    options->name, options->socket_batches ?
                    "workers, cpu_affinity and transmit_wait_us" :
                    "workers, cpu_affinity, transmit_wait_us, receive_batch "
                    "and transmit_batch");
        io->workers = 0;
        io->affinity_count = 0;
        io->transmit_wait_us = 0;
        if (!options->socket_batches) {
            io->receive_batch = 1;
            io->transmit_batch = 1;
        }
    }
    if (io->workers && io->affinity_count &&
            io->workers != io->affinity_count) {
        ogs_error("%s performance: cpu_affinity lists %u CPUs for %u workers",
                options->name, io->affinity_count, io->workers);
        return OGS_ERROR;
    }
#if !defined(__linux__)
    if (io->native || io->receive_batch != 1 || io->transmit_batch != 1) {
        ogs_error("%s native forwarding and socket batches require Linux",
                options->name);
        return OGS_ERROR;
    }
#endif
    if (io->native && !(seen & SEEN_RECEIVE_BATCH))
        io->receive_batch = GLBX_DP_NATIVE_BATCH;
    if (io->native && !(seen & SEEN_TRANSMIT_BATCH))
        io->transmit_batch = GLBX_DP_NATIVE_BATCH;
    if (io->native && !(seen & SEEN_TRANSMIT_WAIT))
        io->transmit_wait_us = GLBX_DP_TRANSMIT_WAIT_USEC;
    return OGS_OK;
}

int glbx_dp_io_config_parse(glbx_dp_io_config_t *io, ogs_yaml_iter_t *parent,
        const glbx_dp_io_options_t *options)
{
    ogs_yaml_iter_t item;
    unsigned int seen = 0;
    const char *key = "performance";

    ogs_yaml_iter_recurse(parent, &item);
    if (io->configured || ogs_yaml_iter_type(&item) != YAML_MAPPING_NODE)
        goto invalid;
    io->configured = true;

    while (ogs_yaml_iter_next(&item)) {
        const struct number_setting *number;
        const char *value;

        key = ogs_yaml_iter_key(&item);
        if (!strcmp(key, "cpu_affinity")) {
            if ((seen & SEEN_CPU_AFFINITY) || !parse_affinity(io, &item))
                goto invalid;
            seen |= SEEN_CPU_AFFINITY;
            continue;
        }
        if (!ogs_yaml_iter_has_value(&item))
            goto invalid;
        value = ogs_yaml_iter_value(&item);
        if (!value)
            goto invalid;

        if (!strcmp(key, "backend")) {
            if ((seen & SEEN_BACKEND) ||
                    (strcmp(value, "socket") && strcmp(value, "native")))
                goto invalid;
            io->native = !strcmp(value, "native");
            seen |= SEEN_BACKEND;
        } else if ((number = find_number_setting(key))) {
            if ((seen & number->seen) ||
                    !parse_number(value, number->minimum, number->maximum,
                        (unsigned int *)((char *)io + number->offset)))
                goto invalid;
            seen |= number->seen;
        } else if (!options->own_key ||
                options->own_key(key, value, options->data) != OGS_OK) {
            goto invalid;
        }
    }
    return settle(io, seen, options);

invalid:
    ogs_error("Invalid or duplicate %s performance setting: %s",
            options->name, key);
    return OGS_ERROR;
}

static int request_buffer(ogs_sock_t *sock, int option, unsigned int requested,
        const char *name, bool worker)
{
    int size = (int)requested;
    socklen_t length = sizeof(size);

    if (!requested)
        return OGS_OK;
    if (setsockopt(sock->fd, SOL_SOCKET, option, (const char *)&size,
                sizeof(size)) != 0 ||
        getsockopt(sock->fd, SOL_SOCKET, option, (char *)&size,
                &length) != 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno,
                "Cannot set or read GTP-U %s%s buffer",
                worker ? "worker " : "", name);
        return OGS_ERROR;
    }
    ogs_info("GTP-U %s%s buffer requested=%u actual=%d",
            worker ? "worker " : "", name, requested, size);
#if defined(__linux__)
    /* Linux doubles the request for its bookkeeping, up to the limit. */
    if (size < (int)(requested * 2))
        ogs_warn("Kernel limited GTP-U %s buffer, see net.core.%s_max",
                name, option == SO_RCVBUF ? "rmem" : "wmem");
#endif
    return OGS_OK;
}

int glbx_dp_io_config_buffers(const glbx_dp_io_config_t *io,
        ogs_sock_t *sock, bool worker)
{
    if (request_buffer(sock, SO_RCVBUF, io->receive_buffer, "receive",
                worker) != OGS_OK ||
        request_buffer(sock, SO_SNDBUF, io->transmit_buffer, "transmit",
                worker) != OGS_OK)
        return OGS_ERROR;
    return OGS_OK;
}
