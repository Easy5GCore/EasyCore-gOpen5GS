/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "glbx-dataplane.h"
#include "ogs-gtp.h"
#include "core/abts.h"

#include <poll.h>

abts_suite *test_dataplane_steering(abts_suite *suite);

#define WORKERS 4
#define NOWHERE -1

typedef struct group_s {
    ogs_socknode_t *node;
    ogs_sock_t *workers[WORKERS];
    int client;
} group_t;

static bool open_group(group_t *group, glbx_dp_unsteerable_e unsteerable)
{
    uint16_t port;

    memset(group, 0, sizeof(*group));
    group->client = socket(AF_INET, SOCK_DGRAM, 0);
    if (group->client < 0)
        return false;
    /* A fixed port is required. Skip ports in use. */
    for (port = 32152 + (getpid() % 1000); port < 34000; port += 7) {
        ogs_sockaddr_t *addr = NULL;

        if (ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", port, 0) != OGS_OK)
            return false;
        group->node = ogs_socknode_new(addr);
        if (!group->node)
            return false;
        if (glbx_dp_socket_group_open(group->node, WORKERS, group->workers,
                    unsteerable, "Steering test") == OGS_OK)
            return true;
        ogs_socknode_free(group->node);
        group->node = NULL;
    }
    return false;
}

static void close_group(group_t *group)
{
    glbx_dp_socket_group_close(group->workers, WORKERS);
    if (group->node)
        ogs_socknode_free(group->node);
    if (group->client >= 0)
        close(group->client);
}

/* The receiving socket: 0 for control, 1..WORKERS for a worker. */
static int deliver(group_t *group, const uint8_t *packet, size_t length)
{
    struct pollfd fds[WORKERS + 1];
    uint8_t buffer[512];
    int i, found = NOWHERE;

    if (sendto(group->client, packet, length, 0, &group->node->addr->sa,
                ogs_sockaddr_len(group->node->addr)) != (ssize_t)length)
        return NOWHERE;
    fds[0].fd = group->node->sock->fd;
    for (i = 0; i < WORKERS; i++)
        fds[i + 1].fd = group->workers[i]->fd;
    for (i = 0; i <= WORKERS; i++)
        fds[i].events = POLLIN;
    if (poll(fds, WORKERS + 1, 1000) <= 0)
        return NOWHERE;
    for (i = 0; i <= WORKERS; i++) {
        while (recv(fds[i].fd, buffer, sizeof(buffer), MSG_DONTWAIT) > 0) {
            /* A second receiver would mean the packet was duplicated. */
            found = found == NOWHERE ? i : WORKERS + 1;
        }
    }
    return found;
}

static bool is_worker(int receiver)
{
    return receiver >= 1 && receiver <= WORKERS;
}

/* More than one bit of a receiver set: traffic reached several workers. */
static bool several(unsigned int receivers)
{
    return (receivers & (receivers - 1)) != 0;
}

static size_t gpdu(uint8_t *packet, uint8_t type, uint32_t teid,
        const uint8_t *inner, size_t inner_length)
{
    uint32_t wire = htobe32(teid);

    packet[0] = OGS_GTP2_VERSION_1 << 5 | OGS_GTPU_FLAGS_PT;
    packet[1] = type;
    packet[2] = inner_length >> 8;
    packet[3] = inner_length & 0xff;
    memcpy(packet + 4, &wire, sizeof(wire));
    memcpy(packet + OGS_GTPV1U_HEADER_LEN, inner, inner_length);
    return OGS_GTPV1U_HEADER_LEN + inner_length;
}

/* A 28-byte IPv4 datagram with an ICMP or UDP header. */
static size_t ipv4(uint8_t *inner, uint8_t protocol, uint16_t source_port,
        uint16_t fragment)
{
    memset(inner, 0, 28);
    inner[0] = 0x45;
    inner[3] = 28;
    inner[6] = fragment >> 8;
    inner[7] = fragment & 0xff;
    inner[8] = 64;
    inner[9] = protocol;
    memcpy(inner + 12, "\x0a\x1e\x64\x02", 4);     /* 10.30.100.2 */
    memcpy(inner + 16, "\xc0\x00\x02\x01", 4);     /* 192.0.2.1 */
    inner[20] = source_port >> 8;
    inner[21] = source_port & 0xff;
    inner[22] = protocol == IPPROTO_UDP ? 0x08 : 0;
    inner[23] = protocol == IPPROTO_UDP ? 0x35 : 0;
    return 28;
}

static int send_ipv4(group_t *group, uint32_t teid, uint8_t protocol,
        uint16_t source_port, uint16_t fragment)
{
    uint8_t inner[28], packet[64];
    size_t length = ipv4(inner, protocol, source_port, fragment);

    return deliver(group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, teid, inner, length));
}

static void test_teid_fallback(abts_case *tc, void *data)
{
    group_t group;
    uint8_t inner[28], packet[64];
    int icmp, worker;
    unsigned int used = 0;
    uint32_t teid;
    uint16_t port;

    if (!open_group(&group, GLBX_DP_UNSTEERABLE_BY_TEID)) {
        ABTS_FAIL(tc, "Cannot open a loopback socket group");
        close_group(&group);
        return;
    }

    /* Inner packets without a steerable flow stay on the TEID's worker. */
    icmp = send_ipv4(&group, 0x1001, IPPROTO_ICMP, 1, 0);
    ABTS_TRUE(tc, is_worker(icmp));
    ABTS_INT_EQUAL(tc, icmp, send_ipv4(&group, 0x1001, IPPROTO_ICMP, 2, 0));
    ABTS_INT_EQUAL(tc, icmp, send_ipv4(&group, 0x1001, IPPROTO_ESP, 3, 0));
    ABTS_INT_EQUAL(tc, icmp,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 4, 0x2000));
    ABTS_INT_EQUAL(tc, icmp,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 4, 0x0010));

    /* A declared GTP-U length shorter than the inner IP datagram. */
    ipv4(inner, IPPROTO_UDP, 5, 0);
    inner[3] = 40;
    ABTS_INT_EQUAL(tc, icmp, deliver(&group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, 0x1001, inner, 28)));

    /* TCP/UDP flows of one bearer still spread across workers. */
    for (port = 40000; port < 40032; port++) {
        worker = send_ipv4(&group, 0x1001, IPPROTO_UDP, port, 0);
        ABTS_TRUE(tc, is_worker(worker));
        if (is_worker(worker))
            used |= 1U << worker;
    }
    ABTS_TRUE(tc, several(used));

    /* Different bearers spread their unsteerable traffic too. */
    used = 0;
    for (teid = 0x2000; teid < 0x2020; teid++) {
        worker = send_ipv4(&group, teid, IPPROTO_ICMP, 1, 0);
        ABTS_TRUE(tc, is_worker(worker));
        if (is_worker(worker))
            used |= 1U << worker;
    }
    ABTS_TRUE(tc, several(used));

    /* GTP-U signalling and TEID 0 reach the control socket. */
    ipv4(inner, IPPROTO_ICMP, 1, 0);
    ABTS_INT_EQUAL(tc, 0, deliver(&group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_END_MARKER, 0x1001, inner, 0)));
    ABTS_INT_EQUAL(tc, 0, deliver(&group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_ECHO_REQ, 0, inner, 0)));
    ABTS_INT_EQUAL(tc, 0, send_ipv4(&group, 0, IPPROTO_ICMP, 1, 0));
    close_group(&group);
}

static void test_control_fallback(abts_case *tc, void *data)
{
    group_t group;
    int worker;

    if (!open_group(&group, GLBX_DP_UNSTEERABLE_TO_CONTROL)) {
        ABTS_FAIL(tc, "Cannot open a loopback socket group");
        close_group(&group);
        return;
    }
    /* The UPF keeps unsteerable inner packets on the owner path. */
    ABTS_INT_EQUAL(tc, 0, send_ipv4(&group, 0x1001, IPPROTO_ICMP, 1, 0));
    ABTS_INT_EQUAL(tc, 0,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 4, 0x2000));
    worker = send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0);
    ABTS_TRUE(tc, is_worker(worker));
    ABTS_INT_EQUAL(tc, worker,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0));
    close_group(&group);
}

/* A second group, such as another daemon's, cannot join an address. */
static void test_address_in_use(abts_case *tc, void *data)
{
    group_t group;
    ogs_socknode_t *second;
    ogs_sockaddr_t *addr = NULL;
    ogs_sock_t *workers[WORKERS];

    if (!open_group(&group, GLBX_DP_UNSTEERABLE_TO_CONTROL)) {
        ABTS_FAIL(tc, "Cannot open a loopback socket group");
        close_group(&group);
        return;
    }
    ABTS_INT_EQUAL(tc, OGS_OK, ogs_copyaddrinfo(&addr, group.node->addr));
    second = ogs_socknode_new(addr);
    ABTS_PTR_NOTNULL(tc, second);
    if (second) {
        ABTS_INT_EQUAL(tc, OGS_ERROR, glbx_dp_socket_group_open(second,
                WORKERS, workers, GLBX_DP_UNSTEERABLE_TO_CONTROL, "Second group"));
        ABTS_PTR_EQUAL(tc, NULL, second->sock);
        ogs_socknode_free(second);
    } else
        ogs_freeaddrinfo(addr);
    close_group(&group);
}

abts_suite *test_dataplane_steering(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_teid_fallback, NULL);
    abts_run_test(suite, test_control_fallback, NULL);
    abts_run_test(suite, test_address_in_use, NULL);

    return suite;
}
