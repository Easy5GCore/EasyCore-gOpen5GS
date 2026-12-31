/* SPDX-License-Identifier: AGPL-3.0-or-later */
#if !defined(ECG_DP_INSIDE) && !defined(ECG_DP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef ECG_DATAPLANE_IO_CONFIG_H
#define ECG_DATAPLANE_IO_CONFIG_H

#include "ogs-app.h"
#include "dataplane-limits.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The performance section of the UPF and SGW-U configuration. */
typedef struct ecg_dp_io_config_s {
    unsigned int receive_batch;     /* Datagrams per system call */
    unsigned int transmit_batch;
    unsigned int receive_buffer;    /* Bytes requested, 0 keeps the default */
    unsigned int transmit_buffer;
    /* Native only: microseconds a worker waits per transmit call for
     * send buffer space before it drops, 0 drops at once */
    unsigned int transmit_wait_us;
    unsigned int workers;           /* Native only, 0 sizes automatically */
    unsigned int affinity_count;    /* Native only */
    unsigned int cpu_affinity[ECG_DP_MAX_WORKERS];
    bool native;
    bool configured;
} ecg_dp_io_config_t;

/* Parses a key of the daemon's own. Returns OGS_OK when it took the key,
 * OGS_ERROR when the key is unknown, repeated or its value invalid. */
typedef int (*ecg_dp_io_key_cb)(const char *key, const char *value,
        void *data);

typedef struct ecg_dp_io_options_s {
    const char *name;           /* For messages: "UPF" or "SGW-U" */
    bool socket_batches;        /* The socket backend batches too */
    ecg_dp_io_key_cb own_key;  /* Optional */
    void *data;                 /* Passed to own_key */
} ecg_dp_io_options_t;

/* The defaults: the socket backend, one datagram per system call. */
void ecg_dp_io_config_init(ecg_dp_io_config_t *io);

/*
 * Parse the performance mapping under parent into io. The socket backend
 * ignores the settings only the native backend uses, with a warning, so a
 * configuration can switch backend by its backend key alone.
 */
int ecg_dp_io_config_parse(ecg_dp_io_config_t *io, ogs_yaml_iter_t *parent,
        const ecg_dp_io_options_t *options);

/* Request receive_buffer and transmit_buffer on a GTP-U socket and log
 * what the kernel granted. worker names a worker socket in the log. */
int ecg_dp_io_config_buffers(const ecg_dp_io_config_t *io,
        ogs_sock_t *sock, bool worker);

#ifdef __cplusplus
}
#endif

#endif
