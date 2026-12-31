/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef TEST_NON3GPP_GTP_PATH_H
#define TEST_NON3GPP_GTP_PATH_H

#include "test-common.h"

#ifdef __cplusplus
extern "C" {
#endif

ogs_socknode_t *test_epdg_server(uint16_t port);
ogs_socknode_t *test_epdg_server_addr(const char *ipv4, uint16_t port);
void test_epdg_close(ogs_socknode_t *node);

ogs_pkbuf_t *test_epdg_read(ogs_socknode_t *node);
ogs_pkbuf_t *test_epdg_read_timeout(ogs_socknode_t *node, int timeout_ms);

/*
 * GTPv2-C Echo Requests (SMF S2b path management) are answered by the
 * read functions with the Restart Counter test_epdg_recovery, or dropped
 * when test_epdg_echo_answer is false, and counted in either case.
 */
extern bool test_epdg_echo_answer;
extern int test_epdg_echo_requests;

/*
 * A peer with Echo answers and a Restart Counter of its own on that
 * socket (the TWAN of s2a-test.c next to an ePDG)
 */
extern ogs_socknode_t *test_echo_peer_node;
extern bool test_echo_peer_answer;
extern uint8_t test_echo_peer_recovery;

void test_s2b_recv(test_sess_t *sess, ogs_pkbuf_t *pkbuf);

int test_s2b_send_create_session_request(test_sess_t *sess, bool handover_ind);
int test_s2b_send_delete_session_request(test_sess_t *sess);

int test_s2b_send_create_bearer_response(
        test_bearer_t *bearer, ogs_gtp_xact_t *xact);
int test_s2b_send_delete_bearer_response(
        test_bearer_t *bearer, ogs_gtp_xact_t *xact);

#ifdef __cplusplus
}
#endif

#endif /* TEST_NON3GPP_GTP_PATH_H */
