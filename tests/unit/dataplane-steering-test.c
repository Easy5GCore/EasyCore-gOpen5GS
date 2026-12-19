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

static bool open_group(group_t *group, glbx_dp_steering_e steering,
        glbx_dp_unsteerable_e unsteerable)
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
                    steering, unsteerable, "Steering test") == OGS_OK)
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

/* The receiver set with every worker in it. */
#define ALL_WORKERS (((1U << WORKERS) - 1) << 1)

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

/* A G-PDU with a sequence number, the other header the relay accepts. */
static size_t gpdu_with_sequence(uint8_t *packet, uint32_t teid,
        uint16_t sequence, const uint8_t *inner, size_t inner_length)
{
    size_t length = OGS_GTPV1U_EXTENSION_HEADER_LEN + inner_length;
    uint8_t *payload = packet + OGS_GTPV1U_HEADER_LEN;

    gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, teid, inner, 0);
    packet[0] |= OGS_GTPU_FLAGS_S;
    packet[2] = length >> 8;
    packet[3] = length & 0xff;
    memset(payload, 0, OGS_GTPV1U_EXTENSION_HEADER_LEN);
    payload[0] = sequence >> 8;
    payload[1] = sequence & 0xff;
    memcpy(payload + OGS_GTPV1U_EXTENSION_HEADER_LEN, inner, inner_length);
    return OGS_GTPV1U_HEADER_LEN + length;
}

/* A G-PDU with one UDP Port extension header of units 4-byte units. The
 * steering program, like the decoder, accepts only one unit. */
static size_t gpdu_with_extension(uint8_t *packet, uint32_t teid,
        uint8_t units, const uint8_t *inner, size_t inner_length)
{
    size_t length = OGS_GTPV1U_EXTENSION_HEADER_LEN + units * 4 + inner_length;
    uint8_t *payload = packet + OGS_GTPV1U_HEADER_LEN;
    uint8_t *extension = payload + OGS_GTPV1U_EXTENSION_HEADER_LEN;

    gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, teid, inner, 0);
    packet[0] |= OGS_GTPU_FLAGS_E;
    packet[2] = length >> 8;
    packet[3] = length & 0xff;
    memset(payload, 0, OGS_GTPV1U_EXTENSION_HEADER_LEN + units * 4);
    payload[3] = OGS_GTP2_EXTENSION_HEADER_TYPE_UDP_PORT;
    extension[0] = units;
    memcpy(extension + units * 4, inner, inner_length);
    return OGS_GTPV1U_HEADER_LEN + length;
}

/* The ports of a TCP or UDP header, or the start of another protocol's. */
static void ports(uint8_t *header, uint8_t protocol, uint16_t source_port)
{
    header[0] = source_port >> 8;
    header[1] = source_port & 0xff;
    header[2] = protocol == IPPROTO_UDP || protocol == IPPROTO_TCP ? 0x08 : 0;
    header[3] = protocol == IPPROTO_UDP || protocol == IPPROTO_TCP ? 0x35 : 0;
}

/* A 28-byte IPv4 datagram with an ICMP, TCP or UDP header. */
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
    ports(inner + 20, protocol, source_port);
    return 28;
}

/* A 48-byte IPv6 packet whose first next header is protocol. */
static size_t ipv6(uint8_t *inner, uint8_t protocol, uint16_t source_port)
{
    memset(inner, 0, 48);
    inner[0] = 0x60;
    inner[5] = 8;
    inner[6] = protocol;
    inner[7] = 64;
    inner[8] = 0x20;                                /* 2001:db8:cafe::2 */
    inner[9] = 0x01;
    inner[10] = 0x0d;
    inner[11] = 0xb8;
    inner[12] = 0xca;
    inner[13] = 0xfe;
    inner[23] = 2;
    inner[24] = 0x20;                               /* 2001:db8::1 */
    inner[25] = 0x01;
    inner[26] = 0x0d;
    inner[27] = 0xb8;
    inner[39] = 1;
    ports(inner + 40, protocol, source_port);
    return 48;
}

static int send_ipv4(group_t *group, uint32_t teid, uint8_t protocol,
        uint16_t source_port, uint16_t fragment)
{
    uint8_t inner[28], packet[64];
    size_t length = ipv4(inner, protocol, source_port, fragment);

    return deliver(group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, teid, inner, length));
}

static int send_ipv6(group_t *group, uint32_t teid, uint8_t protocol,
        uint16_t source_port)
{
    uint8_t inner[48], packet[64];
    size_t length = ipv6(inner, protocol, source_port);

    return deliver(group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, teid, inner, length));
}

/* GTP-U signalling, TEID 0 and malformed GTP-U headers reach the control
 * socket in every steering mode. */
static void expect_control(abts_case *tc, group_t *group)
{
    uint8_t inner[28], packet[64];
    size_t length = ipv4(inner, IPPROTO_UDP, 40000, 0);

    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_END_MARKER, 0x1001, inner, 0)));
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_ECHO_REQ, 0, inner, 0)));
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_ERR_IND, 0, inner, 0)));
    ABTS_INT_EQUAL(tc, 0, send_ipv4(group, 0, IPPROTO_UDP, 40000, 0));
    ABTS_INT_EQUAL(tc, 0, send_ipv6(group, 0, IPPROTO_UDP, 40000));

    /* Not GTPv1 with the GTP protocol type. */
    gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, 0x1001, inner, length);
    packet[0] = OGS_GTP2_VERSION_1 << 5;
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            OGS_GTPV1U_HEADER_LEN + length));
    packet[0] = 2 << 5 | OGS_GTPU_FLAGS_PT;
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            OGS_GTPV1U_HEADER_LEN + length));

    /* A GTP-U length that disagrees with the datagram, either way. */
    gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, 0x1001, inner, length);
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            OGS_GTPV1U_HEADER_LEN + length - 4));
    packet[OGS_GTPV1U_HEADER_LEN + length] = 0;
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            OGS_GTPV1U_HEADER_LEN + length + 1));

    /* Shorter than the mandatory GTP-U header. */
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet, 6));

    /* An extension header longer than the decoder accepts. */
    ABTS_INT_EQUAL(tc, 0, deliver(group, packet,
            gpdu_with_extension(packet, 0x1001, 2, inner, length)));
}

/* The SGW-U: every G-PDU of a tunnel reaches one worker, whatever it
 * carries, and different tunnels spread across all of them. */
static void test_teid_only(abts_case *tc, void *data)
{
    group_t group;
    uint8_t inner[48], packet[96];
    unsigned int used = 0, i;
    int tunnel, worker;
    uint32_t teid;
    uint16_t port;

    /* The program never reads the inner packet, so the fallback for an
     * unsteerable one is never taken: pass the control socket's to show
     * it. */
    if (!open_group(&group, GLBX_DP_STEER_BY_TEID,
                GLBX_DP_UNSTEERABLE_TO_CONTROL)) {
        ABTS_FAIL(tc, "Cannot open a loopback socket group");
        close_group(&group);
        return;
    }

    tunnel = send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0);
    ABTS_TRUE(tc, is_worker(tunnel));

    /* Many TCP and UDP flows over IPv4 and IPv6. In flow mode these
     * spread; see test_teid_fallback(). */
    for (port = 40000; port < 40064; port++) {
        ABTS_INT_EQUAL(tc, tunnel,
                send_ipv4(&group, 0x1001, IPPROTO_UDP, port, 0));
        ABTS_INT_EQUAL(tc, tunnel,
                send_ipv4(&group, 0x1001, IPPROTO_TCP, port, 0));
        ABTS_INT_EQUAL(tc, tunnel,
                send_ipv6(&group, 0x1001, IPPROTO_UDP, port));
        ABTS_INT_EQUAL(tc, tunnel,
                send_ipv6(&group, 0x1001, IPPROTO_TCP, port));
    }

    /* Inner packets without a flow: ICMP, ESP, IPv4 fragments, an IPv6
     * fragment header, ICMPv6 and an inner length that disagrees with the
     * GTP-U header. None reaches the control socket. */
    ABTS_INT_EQUAL(tc, tunnel, send_ipv4(&group, 0x1001, IPPROTO_ICMP, 1, 0));
    ABTS_INT_EQUAL(tc, tunnel, send_ipv4(&group, 0x1001, IPPROTO_ESP, 3, 0));
    ABTS_INT_EQUAL(tc, tunnel,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0x2000));
    ABTS_INT_EQUAL(tc, tunnel,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0x0010));
    ABTS_INT_EQUAL(tc, tunnel,
            send_ipv6(&group, 0x1001, IPPROTO_FRAGMENT, 40000));
    ABTS_INT_EQUAL(tc, tunnel,
            send_ipv6(&group, 0x1001, IPPROTO_ICMPV6, 1));
    ipv4(inner, IPPROTO_UDP, 40000, 0);
    inner[3] = 40;
    ABTS_INT_EQUAL(tc, tunnel, deliver(&group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, 0x1001, inner, 28)));
    inner[0] = 0;
    ABTS_INT_EQUAL(tc, tunnel, deliver(&group, packet,
            gpdu(packet, OGS_GTPU_MSGTYPE_GPDU, 0x1001, inner, 1)));

    /* A sequence number or a well-formed extension header leaves the
     * TEID, and so the worker, unchanged. */
    ipv4(inner, IPPROTO_TCP, 40001, 0);
    ABTS_INT_EQUAL(tc, tunnel, deliver(&group, packet,
            gpdu_with_sequence(packet, 0x1001, 7, inner, 28)));
    ABTS_INT_EQUAL(tc, tunnel, deliver(&group, packet,
            gpdu_with_extension(packet, 0x1001, 1, inner, 28)));

    /* Different tunnels spread over every worker, each on one. */
    for (teid = 0x2000; teid < 0x2040; teid++) {
        worker = send_ipv4(&group, teid, IPPROTO_UDP, 40000, 0);
        ABTS_TRUE(tc, is_worker(worker));
        if (!is_worker(worker))
            continue;
        used |= 1U << worker;
        for (i = 1; i < 4; i++) {
            ABTS_INT_EQUAL(tc, worker,
                    send_ipv4(&group, teid, IPPROTO_TCP, 40000 + i, 0));
            ABTS_INT_EQUAL(tc, worker,
                    send_ipv6(&group, teid, IPPROTO_UDP, 40000 + i));
        }
    }
    ABTS_INT_EQUAL(tc, ALL_WORKERS, used);

    expect_control(tc, &group);
    close_group(&group);
}

static void test_teid_fallback(abts_case *tc, void *data)
{
    group_t group;
    uint8_t inner[28], packet[64];
    int icmp, worker;
    unsigned int used = 0;
    uint32_t teid;
    uint16_t port;

    if (!open_group(&group, GLBX_DP_STEER_BY_FLOW,
                GLBX_DP_UNSTEERABLE_BY_TEID)) {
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
    used = 0;
    for (port = 40000; port < 40032; port++) {
        worker = send_ipv6(&group, 0x1001, IPPROTO_TCP, port);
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

    expect_control(tc, &group);
    close_group(&group);
}

/* The UPF's N3. */
static void test_control_fallback(abts_case *tc, void *data)
{
    group_t group;
    int worker;
    unsigned int used = 0;
    uint16_t port;

    if (!open_group(&group, GLBX_DP_STEER_BY_FLOW,
                GLBX_DP_UNSTEERABLE_TO_CONTROL)) {
        ABTS_FAIL(tc, "Cannot open a loopback socket group");
        close_group(&group);
        return;
    }
    /* The UPF keeps unsteerable inner packets on the owner path. */
    ABTS_INT_EQUAL(tc, 0, send_ipv4(&group, 0x1001, IPPROTO_ICMP, 1, 0));
    ABTS_INT_EQUAL(tc, 0,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 4, 0x2000));
    ABTS_INT_EQUAL(tc, 0,
            send_ipv6(&group, 0x1001, IPPROTO_FRAGMENT, 40000));
    ABTS_INT_EQUAL(tc, 0, send_ipv6(&group, 0x1001, IPPROTO_ICMPV6, 1));
    worker = send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0);
    ABTS_TRUE(tc, is_worker(worker));
    ABTS_INT_EQUAL(tc, worker,
            send_ipv4(&group, 0x1001, IPPROTO_UDP, 40000, 0));
    worker = send_ipv6(&group, 0x1001, IPPROTO_UDP, 40000);
    ABTS_TRUE(tc, is_worker(worker));
    ABTS_INT_EQUAL(tc, worker, send_ipv6(&group, 0x1001, IPPROTO_UDP, 40000));

    /* One bearer's flows spread across workers. */
    for (port = 40000; port < 40032; port++) {
        worker = send_ipv4(&group, 0x1001, IPPROTO_TCP, port, 0);
        ABTS_TRUE(tc, is_worker(worker));
        if (is_worker(worker))
            used |= 1U << worker;
        ABTS_INT_EQUAL(tc, worker,
                send_ipv4(&group, 0x1001, IPPROTO_TCP, port, 0));
    }
    ABTS_TRUE(tc, several(used));

    expect_control(tc, &group);
    close_group(&group);
}

/* A second group, such as another daemon's, cannot join an address. */
static void test_address_in_use(abts_case *tc, void *data)
{
    group_t group;
    ogs_socknode_t *second;
    ogs_sockaddr_t *addr = NULL;
    ogs_sock_t *workers[WORKERS];

    if (!open_group(&group, GLBX_DP_STEER_BY_FLOW,
                GLBX_DP_UNSTEERABLE_TO_CONTROL)) {
        ABTS_FAIL(tc, "Cannot open a loopback socket group");
        close_group(&group);
        return;
    }
    ABTS_INT_EQUAL(tc, OGS_OK, ogs_copyaddrinfo(&addr, group.node->addr));
    second = ogs_socknode_new(addr);
    ABTS_PTR_NOTNULL(tc, second);
    if (second) {
        ABTS_INT_EQUAL(tc, OGS_ERROR, glbx_dp_socket_group_open(second,
                WORKERS, workers, GLBX_DP_STEER_BY_FLOW,
                GLBX_DP_UNSTEERABLE_TO_CONTROL, "Second group"));
        ABTS_PTR_EQUAL(tc, NULL, second->sock);
        ogs_socknode_free(second);
    } else
        ogs_freeaddrinfo(addr);
    close_group(&group);
}

abts_suite *test_dataplane_steering(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_teid_only, NULL);
    abts_run_test(suite, test_teid_fallback, NULL);
    abts_run_test(suite, test_control_fallback, NULL);
    abts_run_test(suite, test_address_in_use, NULL);

    return suite;
}
