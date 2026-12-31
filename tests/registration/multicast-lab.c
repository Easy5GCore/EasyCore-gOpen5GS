/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 Globex Industries */

#include "test-common.h"
#include "multicast-lab.h"

#include <ifaddrs.h>
#include <netinet/ip.h>
#include <netinet/ip6.h>
#include <netinet/udp.h>
#include <poll.h>

#define LAB_LAN4 "192.0.2.2"
#define LAB_LAN6 "2001:db8:60::2"
#define LAB_CONTROL_PORT 34795
#define LAB_SOURCE_PORT 49731
#define LAB_DEST_PORT 45971
#define LAB_HOPS 36
#define LAB_BENCH_PACKETS 1000
#define LAB_BENCH_SIZE 1200

static const char *const lan_groups[] = { "239.214.23.19", "ff15::17a" };
static const char *const ue_groups[] = { "239.214.23.91", "ff15::97d" };
static const char *const mdns_groups[] = { "224.0.0.251", "ff02::fb" };
static const char lan_payload[] = "lan-probe";
static const char ue_payload[] = "ue-packet";
static const char mdns_payload[] =
    "\0\0\0\0\0\1\0\0\0\0\0\0\4_lab\4_tcp\5local\0\0\14\0\1";

static bool readable(int fd, int timeout)
{
    struct pollfd pollfd = { .fd = fd, .events = POLLIN };
    int rv;

    do {
        rv = poll(&pollfd, 1, timeout);
    } while (rv < 0 && errno == EINTR);
    return rv == 1 && (pollfd.revents & POLLIN);
}

static bool send_lan_request(bool ipv6, char mode)
{
    struct sockaddr_in peer = {
        .sin_family = AF_INET, .sin_port = htons(LAB_CONTROL_PORT)
    };
    const char command[] = { ipv6 ? '6' : '4', mode };
    int fd;
    ssize_t size;

    ogs_assert(inet_pton(AF_INET, LAB_LAN4, &peer.sin_addr) == 1);
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return false;
    size = sendto(fd, command, sizeof(command), 0,
            (struct sockaddr *)&peer, sizeof(peer));
    close(fd);
    return size == sizeof(command);
}

static bool proxy_source_on_tun(int family, const uint8_t *source)
{
    struct ifaddrs *list = NULL, *entry;
    bool found = false;

    if (getifaddrs(&list) < 0)
        return false;
    for (entry = list; entry; entry = entry->ifa_next) {
        if (strcmp(entry->ifa_name, "ecgtun") || !entry->ifa_addr ||
                entry->ifa_addr->sa_family != family)
            continue;
        if (family == AF_INET6) {
            const struct sockaddr_in6 *address =
                (const struct sockaddr_in6 *)entry->ifa_addr;
            found = !memcmp(source, &address->sin6_addr, OGS_IPV6_LEN);
        } else {
            const struct sockaddr_in *address =
                (const struct sockaddr_in *)entry->ifa_addr;
            found = !memcmp(source, &address->sin_addr, OGS_IPV4_LEN);
        }
        if (found)
            break;
    }
    freeifaddrs(list);
    return found;
}

static void send_ue_multicast(abts_case *tc, ogs_socknode_t *gtpu,
        test_sess_t *sess, bool ipv6)
{
    ogs_gtp2_header_desc_t header = {
        .type = OGS_GTPU_MSGTYPE_GPDU,
        .teid = sess->upf_n3_teid,
        .pdu_type = OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_UL_PDU_SESSION_INFORMATION,
        .qos_flow_identifier = 1,
    };
    size_t ip_size = ipv6 ? sizeof(struct ip6_hdr) : sizeof(struct ip);
    size_t udp_size = sizeof(struct udphdr) + sizeof(ue_payload) - 1;
    test_bearer_t *flow = test_qos_flow_find_by_qfi(sess, 1);
    ogs_pkbuf_t *buf = ogs_pkbuf_alloc(NULL,
            OGS_GTPV1U_5GC_HEADER_LEN + ip_size + udp_size);
    struct udphdr *udp;

    ogs_assert(buf && flow);
    ogs_pkbuf_reserve(buf, OGS_GTPV1U_5GC_HEADER_LEN);
    memset(ogs_pkbuf_put(buf, ip_size + udp_size), 0, ip_size + udp_size);
    udp = (struct udphdr *)(buf->data + ip_size);
    udp->source = htons(LAB_SOURCE_PORT);
    udp->dest = htons(LAB_DEST_PORT);
    udp->len = htons(udp_size);
    memcpy(udp + 1, ue_payload, sizeof(ue_payload) - 1);

    if (ipv6) {
        struct ip6_hdr *ip = (struct ip6_hdr *)buf->data;
        uint16_t pseudo[(40 + sizeof(struct udphdr) + sizeof(ue_payload)) / 2] = {0};
        uint8_t *bytes = (uint8_t *)pseudo;

        ip->ip6_flow = htonl(6U << 28);
        ip->ip6_plen = udp->len;
        ip->ip6_nxt = IPPROTO_UDP;
        ip->ip6_hlim = LAB_HOPS;
        memcpy(&ip->ip6_src, sess->ue_ip.addr6, sizeof(ip->ip6_src));
        ogs_assert(inet_pton(AF_INET6, ue_groups[1], &ip->ip6_dst) == 1);
        memcpy(bytes, &ip->ip6_src, 16);
        memcpy(bytes + 16, &ip->ip6_dst, 16);
        memcpy(bytes + 34, &udp->len, 2);
        bytes[39] = IPPROTO_UDP;
        memcpy(bytes + 40, udp, udp_size);
        udp->check = ogs_in_cksum(pseudo, 40 + udp_size);
        if (!udp->check)
            udp->check = UINT16_MAX;
    } else {
        struct ip *ip = (struct ip *)buf->data;

        ip->ip_v = 4;
        ip->ip_hl = sizeof(*ip) / 4;
        ip->ip_len = htons(ip_size + udp_size);
        ip->ip_ttl = LAB_HOPS;
        ip->ip_p = IPPROTO_UDP;
        ip->ip_src.s_addr = sess->ue_ip.addr;
        ogs_assert(inet_pton(AF_INET, ue_groups[0], &ip->ip_dst) == 1);
        ip->ip_sum = ogs_in_cksum((uint16_t *)ip, ip_size);
    }

    ABTS_INT_EQUAL(tc, OGS_OK, test_gtpu_send(gtpu, flow, &header, buf));
}

static void expect_copies(abts_case *tc, ogs_socknode_t *gtpu,
        test_sess_t *const *sessions, unsigned int count, bool ipv6,
        unsigned int exclude, const test_sess_t *origin, bool mdns)
{
    unsigned int pending = ((1U << count) - 1) & ~exclude;
    const char *payload = mdns ? mdns_payload : (origin ? ue_payload : lan_payload);
    size_t payload_size = mdns ? sizeof(mdns_payload) - 1 : strlen(payload);
    size_t ip_size = ipv6 ? sizeof(struct ip6_hdr) : sizeof(struct ip);
    size_t inner_size = ip_size + sizeof(struct udphdr) + payload_size;
    uint8_t dest[16], source[16];
    size_t addr_size = ipv6 ? 16 : 4;
    int family = ipv6 ? AF_INET6 : AF_INET;

    const char *group = mdns ? mdns_groups[ipv6] :
        (origin ? ue_groups[ipv6] : lan_groups[ipv6]);

    ogs_assert(inet_pton(family, group, dest) == 1);
    if (origin)
        memcpy(source, ipv6 ? (const void *)origin->ue_ip.addr6 :
                (const void *)&origin->ue_ip.addr, addr_size);
    else if (!mdns)
        ogs_assert(inet_pton(
                    family, ipv6 ? LAB_LAN6 : LAB_LAN4, source) == 1);

    while (pending) {
        ogs_pkbuf_t *buf;
        ogs_gtp2_header_desc_t gtp;
        unsigned int i;
        int offset;
        uint8_t *ip;
        struct udphdr udp;

        if (!readable(gtpu->sock->fd, 3000))
            break;
        buf = test_gtpu_read(gtpu);
        ogs_assert(buf);
        offset = ogs_gtpu_parse_header(&gtp, buf);
        if (offset < 0 || buf->len != (size_t)offset + inner_size) {
            ABTS_TRUE(tc, false);
            ogs_pkbuf_free(buf);
            break;
        }
        ip = buf->data + offset;
        memcpy(&udp, ip + ip_size, sizeof(udp));
        ABTS_INT_EQUAL(tc, OGS_GTPU_MSGTYPE_GPDU, gtp.type);
        ABTS_INT_EQUAL(tc, 1, gtp.qos_flow_identifier);
        ABTS_INT_EQUAL(tc, ipv6 ? 6 : 4, ip[0] >> 4);
        ABTS_INT_EQUAL(tc, mdns ? 255 : LAB_HOPS - 1, ip[ipv6 ? 7 : 8]);
        if (mdns) {
            ABTS_TRUE(tc, proxy_source_on_tun(family, ip + (ipv6 ? 8 : 12)));
        } else {
            ABTS_TRUE(tc, !memcmp(ip + (ipv6 ? 8 : 12), source, addr_size));
        }
        ABTS_TRUE(tc, !memcmp(ip + (ipv6 ? 24 : 16), dest, addr_size));
        ABTS_INT_EQUAL(tc, mdns ? 5353 : LAB_SOURCE_PORT, ntohs(udp.source));
        ABTS_INT_EQUAL(tc, mdns ? 5353 : LAB_DEST_PORT, ntohs(udp.dest));
        ABTS_TRUE(tc,
                !memcmp(ip + ip_size + sizeof(udp), payload, payload_size));

        for (i = 0; i < count; i++) {
            if (sessions[i] && sessions[i]->gnb_n3_teid == gtp.teid)
                break;
        }
        ogs_pkbuf_free(buf);
        if (i == count || !(pending & (1U << i))) {
            ABTS_TRUE(tc, false);
            break;
        }
        pending &= ~(1U << i);
    }
    ABTS_INT_EQUAL(tc, 0, pending);
    ABTS_TRUE(tc, !readable(gtpu->sock->fd, 150));
}

void test_multicast_lab(abts_case *tc, ogs_socknode_t *gtpu,
        test_ue_t **ues, unsigned int count, bool first_session_released)
{
    test_sess_t *sessions[3] = { NULL };
    unsigned int i;

    ogs_assert(count == OGS_ARRAY_SIZE(sessions));
    for (i = first_session_released ? 1 : 0; i < count; i++) {
        sessions[i] = test_sess_find_by_psi(ues[i], 5);
        ogs_assert(sessions[i]);
        if (!first_session_released) {
            test_bearer_t *flow = test_qos_flow_find_by_qfi(sessions[i], 1);
            ogs_assert(flow);
            ABTS_INT_EQUAL(tc, OGS_OK, test_gtpu_send_slacc_rs(gtpu, flow));
            if (!readable(gtpu->sock->fd, 3000)) {
                ABTS_TRUE(tc, false);
                return;
            }
            testgtpu_recv(ues[i], test_gtpu_read(gtpu));
        }
    }

    for (i = 0; i < 2; i++) {
        ABTS_TRUE(tc, send_lan_request(i, first_session_released ? 'r' : 'n'));
        expect_copies(tc, gtpu, sessions, count, i,
                first_session_released ? 1 : 0, NULL, false);
        if (!first_session_released) {
            send_ue_multicast(tc, gtpu, sessions[0], i);
            expect_copies(tc, gtpu, sessions, count, i, 1, sessions[0], false);
            ABTS_TRUE(tc, send_lan_request(i, 'm'));
            expect_copies(tc, gtpu, sessions, count, i, 0, NULL, true);
        }
    }
}

void test_multicast_benchmark(abts_case *tc, ogs_socknode_t *gtpu,
        test_ue_t **ues, unsigned int count, unsigned int released)
{
    uint32_t tunnels[3] = {0};
    bool seen[3][LAB_BENCH_PACKETS] = {{false}};
    unsigned int received[3] = {0};
    ogs_time_t start, end;
    unsigned int i, total = 0;

    ogs_assert(count == OGS_ARRAY_SIZE(tunnels) && released < count);
    for (i = released; i < count; i++) {
        test_sess_t *sess = test_sess_find_by_psi(ues[i], 5);
        ogs_assert(sess);
        tunnels[i] = sess->gnb_n3_teid;
    }

    start = ogs_time_now();
    end = start;
    if (!send_lan_request(false, 'b')) {
        ABTS_TRUE(tc, false);
        return;
    }
    while (readable(gtpu->sock->fd, 1500)) {
        ogs_pkbuf_t *buf = test_gtpu_read(gtpu);
        ogs_gtp2_header_desc_t gtp;
        uint32_t sequence;
        int header_size = ogs_gtpu_parse_header(&gtp, buf);
        size_t payload_offset = header_size + sizeof(struct ip) +
            sizeof(struct udphdr);

        if (header_size < 0 || buf->len != payload_offset + LAB_BENCH_SIZE) {
            ABTS_TRUE(tc, false);
            ogs_pkbuf_free(buf);
            break;
        }
        memcpy(&sequence, buf->data + payload_offset, sizeof(sequence));
        sequence = ntohl(sequence);
        ogs_pkbuf_free(buf);
        for (i = released; i < count && tunnels[i] != gtp.teid; i++) {}
        if (i == count || sequence >= LAB_BENCH_PACKETS || seen[i][sequence]) {
            ABTS_TRUE(tc, false);
            break;
        }
        seen[i][sequence] = true;
        received[i]++;
        total++;
        end = ogs_time_now();
        if (total == (count - released) * LAB_BENCH_PACKETS)
            break;
    }
    printf("\nMulticast lab benchmark: %u sessions, %u/%u GTP copies, "
            "%lld us to last reception\n",
            count - released, total, (count - released) * LAB_BENCH_PACKETS,
            (long long)(end - start));
    for (i = released; i < count; i++)
        printf("  TEID %u: %u/%u copies\n",
                tunnels[i], received[i], LAB_BENCH_PACKETS);
}
