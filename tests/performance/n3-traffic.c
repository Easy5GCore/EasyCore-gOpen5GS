#define _GNU_SOURCE
#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define BURST 32
#define MAX_FLOW 512
#define MAX_PACKET 1536
#define MAX_SAMPLE 65536
#define MAX_SEQUENCE (32U * 1024U * 1024U)
#define FLOW_PORT_BASE 46000
#define UDP_PORT 47000
#define GTP_PORT 2152
/* GTP-U version 1 G-PDU, TS 29.281 clause 5. 5G adds a PDU Session
 * Container extension header, TS 38.415. */
#define GTP_FLAGS 0x30
#define GTP_FLAG_EXTENSION 0x04
#define GTP_GPDU 0xff
#define GTP_HEADER 8
#define GTP_5GC_HEADER 16
#define GTP_PDU_SESSION_CONTAINER 0x85
#define MAGIC 0x474c4258
#define NANOSECONDS 1000000000ULL

struct traffic {
    int gnb, tx, rx, rx_socket, inner, seconds, tx_cpu, rx_cpu;
    unsigned int flows, port_stride, pps, ul_teid, dl_teid, qfi;
    int tx_socket[MAX_FLOW];
    struct in_addr ue, lan, upf;
    struct sockaddr_in destination;
    uint64_t start, finish;
    unsigned int offered, sent, received, duplicates, reordered, invalid, socket_drop;
    unsigned int received_by_flow[MAX_FLOW];
    uint64_t samples[MAX_SAMPLE];
    unsigned int sample_count;
};

static void die(const char *message)
{
    perror(message);
    exit(1);
}

static uint64_t now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time))
        die("clock_gettime");
    return time.tv_sec * NANOSECONDS + time.tv_nsec;
}

static void sleep_until(uint64_t stamp)
{
    struct timespec time = {stamp / NANOSECONDS, stamp % NANOSECONDS};
    int result;
    do {
        result = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &time, NULL);
    } while (result == EINTR);
}

static void set_cpu(int cpu)
{
    cpu_set_t cpus;
    if (cpu < 0)
        return;
    CPU_ZERO(&cpus);
    CPU_SET(cpu, &cpus);
    if (sched_setaffinity(0, sizeof(cpus), &cpus))
        die("sched_setaffinity");
}

static void put16(unsigned char *target, uint16_t value)
{
    value = htons(value);
    memcpy(target, &value, sizeof(value));
}

static void put32(unsigned char *target, uint32_t value)
{
    value = htonl(value);
    memcpy(target, &value, sizeof(value));
}

static uint32_t get32(const unsigned char *source)
{
    uint32_t value;
    memcpy(&value, source, sizeof(value));
    return ntohl(value);
}

static unsigned int get16(const unsigned char *source)
{
    return ((unsigned int)source[0] << 8) | source[1];
}

static unsigned int ipv4_checksum(const unsigned char *data)
{
    unsigned int total = 0;
    for (int index = 0; index < 20; index += 2)
        total += get16(data + index);
    while (total >> 16)
        total = (total & 0xffff) + (total >> 16);
    return ~total & 0xffff;
}

static unsigned int flow_port(const struct traffic *traffic, unsigned int flow)
{
    return FLOW_PORT_BASE + flow * traffic->port_stride;
}

/* 5G sessions carry a PDU Session Container. EPC bearers (QFI 0) use the
 * plain 8-byte G-PDU header that an eNB sends on S1-U. */
static unsigned int gtp_header_length(const struct traffic *traffic)
{
    return traffic->qfi ? GTP_5GC_HEADER : GTP_HEADER;
}

static void build_header(const struct traffic *traffic, unsigned char *packet,
        unsigned int flow)
{
    unsigned int header = gtp_header_length(traffic);
    unsigned char *ip = packet + header;
    packet[0] = traffic->qfi ? GTP_FLAGS | GTP_FLAG_EXTENSION : GTP_FLAGS;
    packet[1] = GTP_GPDU;
    put16(packet + 2, traffic->inner + header - GTP_HEADER);
    put32(packet + 4, traffic->ul_teid);
    if (traffic->qfi) {
        packet[11] = GTP_PDU_SESSION_CONTAINER;
        packet[12] = 1;
        packet[13] = 0x10;
        packet[14] = traffic->qfi;
    }
    ip[0] = 0x45;
    put16(ip + 2, traffic->inner);
    ip[8] = 64;
    ip[9] = IPPROTO_UDP;
    memcpy(ip + 12, &traffic->ue, 4);
    memcpy(ip + 16, &traffic->lan, 4);
    put16(ip + 10, ipv4_checksum(ip));
    put16(ip + 20, flow_port(traffic, flow));
    put16(ip + 22, UDP_PORT);
    put16(ip + 24, traffic->inner - 20);
}

static int create_socket(struct in_addr address, int port, int receiver)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    int option = 4 * 1024 * 1024;
    int enabled = 1;
    struct sockaddr_in endpoint = {.sin_family = AF_INET,
                                   .sin_addr = address, .sin_port = htons(port)};
    if (fd < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &option, sizeof(option)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &option, sizeof(option)) ||
        (receiver && setsockopt(fd, SOL_SOCKET, SO_RXQ_OVFL, &enabled, sizeof(enabled))) ||
        bind(fd, (struct sockaddr*)&endpoint, sizeof(endpoint)))
        die("socket setup");
    return fd;
}

static void *transmit(void *argument)
{
    struct traffic *flow = argument;
    struct mmsghdr messages[BURST] = {0};
    struct iovec iov[BURST] = {0};
    unsigned char packets[BURST][MAX_PACKET] = {{0}};
    int header = gtp_header_length(flow);
    int offset = flow->gnb ? header + 28 : 0;
    int length = flow->gnb ? flow->inner + header : flow->inner - 28;
    unsigned int sequence = 0;

    set_cpu(flow->tx_cpu);
    for (int index = 0; index < BURST; index++) {
        iov[index].iov_base = packets[index];
        iov[index].iov_len = length;
        messages[index].msg_hdr.msg_iov = &iov[index];
        messages[index].msg_hdr.msg_iovlen = 1;
        messages[index].msg_hdr.msg_name = &flow->destination;
        messages[index].msg_hdr.msg_namelen = sizeof(flow->destination);
        put32(packets[index] + offset, MAGIC);
    }
    sleep_until(flow->start);
    while (sequence < MAX_SEQUENCE - BURST) {
        uint64_t scheduled = flow->start;
        uint64_t stamp;
        unsigned int id = sequence / BURST % flow->flows;
        int delivered;
        if (flow->pps)
            scheduled += sequence * NANOSECONDS / flow->pps;
        if (scheduled >= flow->finish || now() >= flow->finish)
            break;
        if (flow->pps && now() < scheduled)
            sleep_until(scheduled);
        stamp = htobe64(now());
        for (int index = 0; index < BURST; index++) {
            if (flow->gnb) {
                /* Clear the inner IPv4 checksum before recomputing it. */
                packets[index][header + 10] = 0;
                packets[index][header + 11] = 0;
                build_header(flow, packets[index], id);
            }
            put32(packets[index] + offset + 4, sequence + index);
            memcpy(packets[index] + offset + 8, &stamp, 8);
        }
        delivered = sendmmsg(flow->gnb ? flow->rx_socket : flow->tx_socket[id],
                messages, BURST, MSG_DONTWAIT);
        if (delivered < 0 && errno != EAGAIN && errno != ENOBUFS && errno != EINTR)
            die("sendmmsg");
        if (delivered > 0)
            flow->sent += delivered;
        sequence += BURST;
    }
    flow->offered = sequence;
    return NULL;
}

static const unsigned char *inner_udp(const unsigned char *packet,
        unsigned int length, unsigned int teid, unsigned int inner)
{
    unsigned int header = 8;
    if (length < header || get32(packet + 4) != teid || packet[1] != 255 ||
            get16(packet + 2) + 8 != length)
        return NULL;
    if (packet[0] & 7) {
        if (length < 12)
            return NULL;
        header = 12;
        for (unsigned int next = (packet[0] & 4) ? packet[11] : 0; next; ) {
            unsigned int extension;
            if (header >= length)
                return NULL;
            extension = 4 * packet[header];
            if (!extension || header + extension > length)
                return NULL;
            header += extension;
            next = packet[header - 1];
        }
    }
    if (length != header + inner || packet[header] != 0x45 ||
            packet[header + 9] != IPPROTO_UDP ||
            get16(packet + header + 22) != UDP_PORT)
        return NULL;
    return packet + header + 28;
}

static void *receive(void *argument)
{
    struct traffic *flow = argument;
    unsigned char *seen = calloc(MAX_SEQUENCE / 8, 1);
    uint32_t last[MAX_FLOW];
    struct sockaddr_in sources[BURST];
    unsigned char packets[BURST][MAX_PACKET];
    unsigned char control[BURST][CMSG_SPACE(sizeof(unsigned int))];
    struct mmsghdr messages[BURST] = {0};
    struct iovec iov[BURST];
    struct pollfd waiter = {.fd = flow->rx_socket, .events = POLLIN};

    if (!seen)
        die("sequence tracker");
    set_cpu(flow->rx_cpu);
    for (unsigned int index = 0; index < MAX_FLOW; index++)
        last[index] = UINT32_MAX;
    for (int index = 0; index < BURST; index++) {
        iov[index].iov_base = packets[index];
        iov[index].iov_len = MAX_PACKET;
        messages[index].msg_hdr.msg_iov = &iov[index];
        messages[index].msg_hdr.msg_iovlen = 1;
        messages[index].msg_hdr.msg_name = &sources[index];
        messages[index].msg_hdr.msg_control = control[index];
    }
    while (now() < flow->finish + NANOSECONDS) {
        int count;
        uint64_t stamp;
        if (poll(&waiter, 1, 20) <= 0)
            continue;
        for (int index = 0; index < BURST; index++) {
            messages[index].msg_hdr.msg_controllen = sizeof(control[index]);
            messages[index].msg_hdr.msg_namelen = sizeof(sources[index]);
        }
        count = recvmmsg(flow->rx_socket, messages, BURST, MSG_DONTWAIT, NULL);
        if (count < 0) {
            if (errno != EAGAIN && errno != EINTR)
                die("recvmmsg");
            continue;
        }
        stamp = now();
        for (int index = 0; index < count; index++) {
            struct msghdr *message = &messages[index].msg_hdr;
            const unsigned char *payload = packets[index];
            unsigned int sequence, port, id;
            uint64_t sent;
            for (struct cmsghdr *item = CMSG_FIRSTHDR(message); item;
                    item = CMSG_NXTHDR(message, item)) {
                if (item->cmsg_level == SOL_SOCKET && item->cmsg_type == SO_RXQ_OVFL)
                    memcpy(&flow->socket_drop, CMSG_DATA(item), sizeof(flow->socket_drop));
            }
            if (flow->gnb && sources[index].sin_addr.s_addr == flow->upf.s_addr) {
                payload = inner_udp(payload, messages[index].msg_len, flow->dl_teid, flow->inner);
                port = payload ? get16(payload - 8) : 0;
            } else if (!flow->gnb && sources[index].sin_addr.s_addr == flow->ue.s_addr &&
                       messages[index].msg_len == (unsigned int)flow->inner - 28) {
                port = ntohs(sources[index].sin_port);
            } else {
                payload = NULL;
                port = 0;
            }
            id = port - FLOW_PORT_BASE;
            if (flow->port_stride != 1) {
                if (id % flow->port_stride)
                    id = UINT32_MAX;
                else
                    id /= flow->port_stride;
            }
            if (!payload || port < FLOW_PORT_BASE || id >= flow->flows || get32(payload) != MAGIC ||
                    (sequence = get32(payload + 4)) >= MAX_SEQUENCE) {
                flow->invalid++;
                continue;
            }
            memcpy(&sent, payload + 8, sizeof(sent));
            sent = be64toh(sent);
            if (sent < flow->start || sent > stamp) {
                flow->invalid++;
                continue;
            }
            if (seen[sequence / 8] & (1 << (sequence % 8))) {
                flow->duplicates++;
                continue;
            }
            seen[sequence / 8] |= 1 << (sequence % 8);
            flow->received++;
            flow->received_by_flow[id]++;
            if (last[id] != UINT32_MAX && sequence < last[id])
                flow->reordered++;
            else
                last[id] = sequence;
            if (!(sequence & 63) && flow->sample_count < MAX_SAMPLE)
                flow->samples[flow->sample_count++] = stamp - sent;
        }
    }
    free(seen);
    return NULL;
}

static struct in_addr address(const char *input)
{
    struct in_addr result;
    if (inet_pton(AF_INET, input, &result) != 1) {
        fprintf(stderr, "invalid IPv4 address: %s\n", input);
        exit(2);
    }
    return result;
}

static int compare(const void *left, const void *right)
{
    uint64_t a = *(const uint64_t*)left;
    uint64_t b = *(const uint64_t*)right;
    return (a > b) - (a < b);
}

static double percentile(const struct traffic *traffic, unsigned int rank)
{
    return traffic->sample_count ?
           traffic->samples[(traffic->sample_count - 1) * rank / 100] / 1000.0 : 0.0;
}

int main(int argc, char **argv)
{
    struct traffic traffic = {0};
    pthread_t sender, receiver;
    struct in_addr local, upf;
    struct timespec cpu_start, cpu_finish;
    unsigned long long begin;
    int fd;

    if (argc != 17 && argc != 18) {
        fprintf(stderr, "side mode UE LAN gNB UPF UL-TEID DL-TEID QFI bytes pps sec flows txcpu rxcpu gate [port-stride]\n");
        return 2;
    }
    traffic.gnb = !strcmp(argv[1], "gnb");
    traffic.tx = !strcmp(argv[2], "both") || !strcmp(argv[2], "tx");
    traffic.rx = !strcmp(argv[2], "both") || !strcmp(argv[2], "rx");
    traffic.ue = address(argv[3]);
    traffic.lan = address(argv[4]);
    local = traffic.gnb ? address(argv[5]) : traffic.lan;
    upf = traffic.upf = address(argv[6]);
    traffic.ul_teid = strtoul(argv[7], NULL, 10);
    traffic.dl_teid = strtoul(argv[8], NULL, 10);
    traffic.qfi = strtoul(argv[9], NULL, 10);
    traffic.inner = atoi(argv[10]);
    traffic.pps = strtoul(argv[11], NULL, 10);
    traffic.seconds = atoi(argv[12]);
    traffic.flows = strtoul(argv[13], NULL, 10);
    traffic.tx_cpu = atoi(argv[14]);
    traffic.rx_cpu = atoi(argv[15]);
    traffic.port_stride = 1;
    if (argc == 18) {
        char *end;
        unsigned long stride = strtoul(argv[17], &end, 10);

        if (end == argv[17] || *end || !stride || stride > UINT16_MAX - FLOW_PORT_BASE) {
            fprintf(stderr, "invalid flow source port stride\n");
            return 2;
        }
        traffic.port_stride = stride;
    }
    if ((!traffic.tx && !traffic.rx) || traffic.inner < 64 || traffic.inner > 1400 ||
            traffic.seconds < 1 || traffic.seconds > 120 || !traffic.flows ||
            traffic.flows > MAX_FLOW || traffic.qfi > 63 ||
            traffic.tx_cpu < 0 || traffic.rx_cpu < 0 ||
            traffic.tx_cpu >= CPU_SETSIZE || traffic.rx_cpu >= CPU_SETSIZE) {
        fprintf(stderr, "invalid traffic configuration\n");
        return 2;
    }
    if (flow_port(&traffic, traffic.flows - 1) > UINT16_MAX ||
            ((UDP_PORT - FLOW_PORT_BASE) % traffic.port_stride == 0 &&
             (UDP_PORT - FLOW_PORT_BASE) / traffic.port_stride < traffic.flows)) {
        fprintf(stderr, "flow source ports overlap the receiver or exceed the UDP port range\n");
        return 2;
    }
    traffic.destination.sin_family = AF_INET;
    traffic.destination.sin_addr = traffic.gnb ? upf : traffic.ue;
    traffic.destination.sin_port = htons(traffic.gnb ? GTP_PORT : UDP_PORT);
    traffic.rx_socket = create_socket(local, traffic.gnb ? GTP_PORT : UDP_PORT, traffic.rx);
    if (!traffic.gnb && traffic.tx)
        for (unsigned int index = 0; index < traffic.flows; index++)
            traffic.tx_socket[index] = create_socket(local, flow_port(&traffic, index), 0);
    puts("ready");
    fflush(stdout);
    while ((fd = open(argv[16], O_RDONLY | O_CLOEXEC)) < 0) {
        if (errno != ENOENT)
            die("start file");
        sleep_until(now() + 1000000);
    }
    FILE *gate = fdopen(fd, "r");
    if (!gate || fscanf(gate, "%llu", &begin) != 1)
        die("parse gate");
    fclose(gate);
    traffic.start = begin;
    traffic.finish = traffic.start + traffic.seconds * NANOSECONDS;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_start);
    if (traffic.rx && pthread_create(&receiver, NULL, receive, &traffic))
        die("receiver thread");
    if (traffic.tx && pthread_create(&sender, NULL, transmit, &traffic))
        die("sender thread");
    if (traffic.tx)
        pthread_join(sender, NULL);
    if (traffic.rx)
        pthread_join(receiver, NULL);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_finish);
    qsort(traffic.samples, traffic.sample_count, sizeof(traffic.samples[0]), compare);
    printf("{\"offered\":%u,\"sent\":%u,\"received\":%u,\"duplicates\":%u,\"reordered\":%u,"
           "\"invalid\":%u,\"socket_drop\":%u,\"latency_samples\":%u,"
           "\"p50_us\":%.2f,\"p95_us\":%.2f,\"p99_us\":%.2f,\"max_sampled_us\":%.2f,"
           "\"cpu_seconds\":%.4f,\"received_by_flow\":[",
           traffic.offered, traffic.sent, traffic.received, traffic.duplicates, traffic.reordered,
           traffic.invalid, traffic.socket_drop, traffic.sample_count,
           percentile(&traffic, 50), percentile(&traffic, 95), percentile(&traffic, 99),
           percentile(&traffic, 100),
           cpu_finish.tv_sec - cpu_start.tv_sec +
           (cpu_finish.tv_nsec - cpu_start.tv_nsec) / 1e9);
    for (unsigned int index = 0; index < traffic.flows; index++)
        printf("%s%u", index ? "," : "", traffic.received_by_flow[index]);
    puts("]}");
    return 0;
}
