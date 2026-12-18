/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "context.h"

static sgwu_context_t self;

int __sgwu_log_domain;

static OGS_POOL(sgwu_sess_pool, sgwu_sess_t);
static OGS_POOL(sgwu_sxa_seid_pool, ogs_pool_id_t);

static int context_initialized = 0;

void sgwu_context_init(void)
{
    ogs_assert(context_initialized == 0);

    /* Initialize SGWU context */
    memset(&self, 0, sizeof(sgwu_context_t));

    ogs_log_install_domain(&__sgwu_log_domain, "sgwu", ogs_core()->log.level);

    /* Setup UP Function Features */
    ogs_pfcp_self()->up_function_features.ftup = 1;
    ogs_pfcp_self()->up_function_features.empu = 1;
    ogs_pfcp_self()->up_function_features_len = 2;

    ogs_list_init(&self.sess_list);
    ogs_pool_init(&sgwu_sess_pool, ogs_app()->pool.sess);
    ogs_pool_init(&sgwu_sxa_seid_pool, ogs_app()->pool.sess);
    ogs_pool_random_id_generate(&sgwu_sxa_seid_pool);

    self.sgwu_sxa_seid_hash = ogs_hash_make();
    ogs_assert(self.sgwu_sxa_seid_hash);
    self.sgwc_sxa_f_seid_hash = ogs_hash_make();
    ogs_assert(self.sgwc_sxa_f_seid_hash);

    context_initialized = 1;
}

void sgwu_context_final(void)
{
    ogs_assert(context_initialized == 1);

    sgwu_sess_remove_all();

    ogs_assert(self.sgwu_sxa_seid_hash);
    ogs_hash_destroy(self.sgwu_sxa_seid_hash);
    ogs_assert(self.sgwc_sxa_f_seid_hash);
    ogs_hash_destroy(self.sgwc_sxa_f_seid_hash);

    ogs_pool_final(&sgwu_sess_pool);
    ogs_pool_final(&sgwu_sxa_seid_pool);

    context_initialized = 0;
}

sgwu_context_t *sgwu_self(void)
{
    return &self;
}

static int sgwu_context_prepare(void)
{
    sgwu_self()->io.receive_batch = 1;
    sgwu_self()->io.transmit_batch = 1;
    return OGS_OK;
}

static int parse_io_config(ogs_yaml_iter_t *parent)
{
    sgwu_io_config_t *io = &sgwu_self()->io;
    ogs_yaml_iter_t item;
    unsigned int seen = 0;
    const char *field = "performance";

    ogs_yaml_iter_recurse(parent, &item);
    if (io->configured || ogs_yaml_iter_type(&item) != YAML_MAPPING_NODE)
        goto invalid;
    io->configured = true;

    while (ogs_yaml_iter_next(&item)) {
        unsigned int *target, limit, bit;
        unsigned int minimum = 0;
        unsigned long value;
        const char *input;

        field = ogs_yaml_iter_key(&item);
        if (!strcmp(field, "cpu_affinity")) {
            ogs_yaml_iter_t list;

            if (seen & (1U << 6))
                goto invalid;
            seen |= 1U << 6;
            ogs_yaml_iter_recurse(&item, &list);
            if (ogs_yaml_iter_type(&list) != YAML_SEQUENCE_NODE)
                goto invalid;
            while (ogs_yaml_iter_next(&list)) {
                unsigned int i;

                if (!ogs_yaml_iter_has_value(&list))
                    goto invalid;
                input = ogs_yaml_iter_value(&list);
                if (!*input || input[strspn(input, "0123456789")] ||
                        io->affinity_count == SGWU_NATIVE_MAX_WORKERS)
                    goto invalid;
                errno = 0;
                value = strtoul(input, NULL, 10);
                if (errno || value >= 1024)
                    goto invalid;
                for (i = 0; i < io->affinity_count; i++)
                    if (io->cpu_affinity[i] == value)
                        goto invalid;
                io->cpu_affinity[io->affinity_count++] = value;
            }
            if (!io->affinity_count)
                goto invalid;
            continue;
        }
        if (!ogs_yaml_iter_has_value(&item))
            goto invalid;
        input = ogs_yaml_iter_value(&item);
        if (!input)
            goto invalid;
        if (!strcmp(field, "backend")) {
            if ((seen & 1U) ||
                    (strcmp(input, "socket") && strcmp(input, "native")))
                goto invalid;
            io->native = !strcmp(input, "native");
            seen |= 1U;
            continue;
        } else if (!strcmp(field, "receive_batch")) {
            target = &io->receive_batch;
            limit = SGWU_IO_MAX_BATCH;
            minimum = 1;
            bit = 1U << 1;
        } else if (!strcmp(field, "transmit_batch")) {
            target = &io->transmit_batch;
            limit = SGWU_IO_MAX_BATCH;
            minimum = 1;
            bit = 1U << 2;
        } else if (!strcmp(field, "receive_buffer")) {
            target = &io->receive_buffer;
            limit = SGWU_IO_MAX_SOCKET_BUFFER;
            bit = 1U << 3;
        } else if (!strcmp(field, "transmit_buffer")) {
            target = &io->transmit_buffer;
            limit = SGWU_IO_MAX_SOCKET_BUFFER;
            bit = 1U << 4;
        } else if (!strcmp(field, "workers")) {
            target = &io->workers;
            limit = SGWU_NATIVE_MAX_WORKERS;
            minimum = 1;
            bit = 1U << 5;
        } else
            goto invalid;

        if ((seen & bit) || !*input || input[strspn(input, "0123456789")])
            goto invalid;
        seen |= bit;
        errno = 0;
        value = strtoul(input, NULL, 10);
        if (errno || value < minimum || value > limit)
            goto invalid;
        *target = (unsigned int)value;
    }

    /* The socket backend relays one datagram per system call. Batches,
     * workers and CPUs describe the native backend only. */
    field = "workers, cpu_affinity, receive_batch, or transmit_batch";
    if ((!io->native && (io->workers || io->affinity_count ||
                    (seen & ((1U << 1) | (1U << 2))))) ||
            (io->workers && io->affinity_count &&
                io->workers != io->affinity_count))
        goto invalid;

#if !defined(__linux__)
    if (io->native) {
        ogs_error("Native SGW-U forwarding requires Linux");
        return OGS_ERROR;
    }
#endif
    if (io->native && !(seen & (1U << 1)))
        io->receive_batch = 16;
    if (io->native && !(seen & (1U << 2)))
        io->transmit_batch = 16;
    return OGS_OK;

invalid:
    ogs_error("Invalid or duplicate SGW-U performance setting: %s", field);
    return OGS_ERROR;
}

static int sgwu_context_validation(void)
{
    if (ogs_list_first(&ogs_gtp_self()->gtpu_list) == NULL) {
        ogs_error("No sgwu.gtpu in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    return OGS_OK;
}

int sgwu_context_parse_config(void)
{
    int rv;
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;

    document = ogs_app()->document;
    ogs_assert(document);

    rv = sgwu_context_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if (!strcmp(root_key, "sgwu")) {
            ogs_yaml_iter_t sgwu_iter;
            ogs_yaml_iter_recurse(&root_iter, &sgwu_iter);
            while (ogs_yaml_iter_next(&sgwu_iter)) {
                const char *sgwu_key = ogs_yaml_iter_key(&sgwu_iter);
                ogs_assert(sgwu_key);
                if (!strcmp(sgwu_key, "gtpu")) {
                    /* handle config in gtp library */
                } else if (!strcmp(sgwu_key, "pfcp")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(sgwu_key, "sgwc")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(sgwu_key, "performance")) {
                    rv = parse_io_config(&sgwu_iter);
                    if (rv != OGS_OK) return rv;
                } else
                    ogs_warn("unknown key `%s`", sgwu_key);
            }
        }
    }

    rv = sgwu_context_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

sgwu_sess_t *sgwu_sess_add(ogs_pfcp_f_seid_t *cp_f_seid)
{
    sgwu_sess_t *sess = NULL;

    ogs_assert(cp_f_seid);

    ogs_pool_id_calloc(&sgwu_sess_pool, &sess);
    if (!sess) {
        ogs_error("ogs_pool_id_calloc() is failed");
        return NULL;
    }

    ogs_pfcp_pool_init(&sess->pfcp);

    /* Set SEID */
    ogs_pool_alloc(&sgwu_sxa_seid_pool, &sess->sgwu_sxa_seid_node);
    ogs_assert(sess->sgwu_sxa_seid_node);

    sess->sgwu_sxa_seid = *(sess->sgwu_sxa_seid_node);

    ogs_hash_set(self.sgwu_sxa_seid_hash, &sess->sgwu_sxa_seid,
            sizeof(sess->sgwu_sxa_seid), sess);

    /* Since F-SEID is composed of ogs_ip_t and uint64-seid,
     * all these values must be put into the structure-sgwc_sxa_f_eid
     * before creating hash */
    sess->sgwc_sxa_f_seid.seid = cp_f_seid->seid;
    ogs_assert(OGS_OK ==
            ogs_pfcp_f_seid_to_ip(cp_f_seid, &sess->sgwc_sxa_f_seid.ip));

    ogs_hash_set(self.sgwc_sxa_f_seid_hash, &sess->sgwc_sxa_f_seid,
            sizeof(sess->sgwc_sxa_f_seid), sess);

    ogs_info("UE F-SEID[UP:0x%lx CP:0x%lx]",
        (long)sess->sgwu_sxa_seid, (long)sess->sgwc_sxa_f_seid.seid);

    ogs_list_add(&self.sess_list, sess);

    ogs_info("[Added] Number of SGWU-Sessions is now %d",
            ogs_list_count(&self.sess_list));

    return sess;
}

int sgwu_sess_remove(sgwu_sess_t *sess)
{
    ogs_assert(sess);

    ogs_list_remove(&self.sess_list, sess);
    ogs_pfcp_sess_clear(&sess->pfcp);

    ogs_hash_set(self.sgwu_sxa_seid_hash, &sess->sgwu_sxa_seid,
            sizeof(sess->sgwu_sxa_seid), NULL);

    ogs_hash_set(self.sgwc_sxa_f_seid_hash, &sess->sgwc_sxa_f_seid,
            sizeof(sess->sgwc_sxa_f_seid), NULL);

    ogs_pfcp_pool_final(&sess->pfcp);

    ogs_pool_free(&sgwu_sxa_seid_pool, sess->sgwu_sxa_seid_node);
    ogs_pool_id_free(&sgwu_sess_pool, sess);

    ogs_info("[Removed] Number of SGWU-sessions is now %d",
            ogs_list_count(&self.sess_list));

    return OGS_OK;
}

void sgwu_sess_remove_all(void)
{
    sgwu_sess_t *sess = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.sess_list, next, sess) {
        sgwu_sess_remove(sess);
    }
}

sgwu_sess_t *sgwu_sess_find_by_sgwc_sxa_f_seid(ogs_pfcp_f_seid_t *f_seid)
{
    struct {
        uint64_t seid;
        ogs_ip_t ip;
    } key;

    ogs_assert(f_seid);
    /* The hash compares the complete key, including structure padding. */
    memset(&key, 0, sizeof(key));
    ogs_assert(OGS_OK == ogs_pfcp_f_seid_to_ip(f_seid, &key.ip));
    key.seid = f_seid->seid;

    return ogs_hash_get(self.sgwc_sxa_f_seid_hash, &key, sizeof(key));
}

sgwu_sess_t *sgwu_sess_find_by_sgwu_sxa_seid(uint64_t seid)
{
    return ogs_hash_get(self.sgwu_sxa_seid_hash, &seid, sizeof(seid));
}

sgwu_sess_t *sgwu_sess_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&sgwu_sess_pool, id);
}

sgwu_sess_t *sgwu_sess_add_by_message(ogs_pfcp_message_t *message)
{
    sgwu_sess_t *sess = NULL;

    ogs_pfcp_f_seid_t f_seid;

    ogs_pfcp_session_establishment_request_t *req =
        &message->pfcp_session_establishment_request;;

    if (req->cp_f_seid.presence == 0) {
        ogs_error("No CP F-SEID");
        return NULL;
    }
    if (ogs_pfcp_parse_f_seid(&f_seid, &req->cp_f_seid) == 0) {
        ogs_error("Invalid CP F-SEID");
        return NULL;
    }

    sess = sgwu_sess_find_by_sgwc_sxa_f_seid(&f_seid);
    if (!sess) {
        sess = sgwu_sess_add(&f_seid);
        if (!sess) {
            ogs_error("No Session Context");
            return NULL;
        }
    }
    ogs_assert(sess);

    return sess;
}
