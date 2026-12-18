#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

static volatile sig_atomic_t done;

static void stop(int signal_number)
{
    (void)signal_number;
    done = 1;
}

static void die(const char *message)
{
    perror(message);
    exit(1);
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

static unsigned int get16(const unsigned char *source)
{
    return ((unsigned int)source[0] << 8) | source[1];
}

static struct sockaddr_in endpoint(const char *address)
{
    struct sockaddr_in socket_address = {.sin_family = AF_INET, .sin_port = htons(2152)};
    if (inet_pton(AF_INET, address, &socket_address.sin_addr) != 1) {
        fprintf(stderr, "invalid fixture IPv4 peer: %s\n", address);
        exit(2);
    }
    return socket_address;
}

static unsigned int gtp_header(const unsigned char *packet, size_t length, const unsigned char *teid)
{
    unsigned int offset = 8;
    if (length < 8 || (packet[0] >> 5) != 1 || packet[1] != 255 ||
            memcmp(packet + 4, teid, 4) || get16(packet + 2) + 8 != length)
        return 0;
    if (packet[0] & 7) {
        if (length < 12)
            return 0;
        offset = 12;
        for (unsigned int next = (packet[0] & 4) ? packet[11] : 0; next; ) {
            unsigned int extension;
            if (offset >= length)
                return 0;
            extension = packet[offset] * 4;
            if (!extension || offset + extension > length)
                return 0;
            offset += extension;
            next = packet[offset - 1];
        }
    }
    return offset;
}

int main(int argc, char **argv)
{
    int n3, ue_netns, tun;
    struct sockaddr_in local, peer;
    struct ifreq device = {.ifr_name = "perf-ue0", .ifr_flags = IFF_TUN | IFF_NO_PI};
    /* A GTP-U G-PDU header with a PDU Session Container, TS 29.281 and
     * TS 38.415: flags, type, length, TEID, sequence, N-PDU, next type,
     * then the container's length, PDU type and QFI. */
    unsigned char uplink[16] = {0x34, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x85, 1, 0x10, 0, 0};
    unsigned char downlink[4];
    size_t uplink_length = sizeof(uplink);
    unsigned int buffer = 4 * 1024 * 1024;
    unsigned long long sent[2] = {0}, dropped[2] = {0};
    struct sigaction action = {.sa_handler = stop};

    if (argc != 6) {
        fprintf(stderr, "gNB IPv4, UPF IPv4, uplink TEID, downlink TEID, QFI required\n");
        return 2;
    }
    local = endpoint(argv[1]);
    peer = endpoint(argv[2]);
    put32(uplink + 4, strtoul(argv[3], NULL, 10));
    put32(downlink, strtoul(argv[4], NULL, 10));
    uplink[14] = strtoul(argv[5], NULL, 10);
    /* An EPC bearer (QFI 0) uses the plain 8-byte S1-U G-PDU header. */
    if (!uplink[14]) {
        uplink[0] &= ~0x04;     /* No extension header */
        uplink_length = 8;
    }
    n3 = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (n3 < 0 || bind(n3, (struct sockaddr*)&local, sizeof(local)) ||
            connect(n3, (struct sockaddr*)&peer, sizeof(peer)) ||
            setsockopt(n3, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer)) ||
            setsockopt(n3, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer)))
        die("N3 socket");

    /* Socket remains in the core namespace, even after joining the lab UE. */
    ue_netns = open("/run/netns/perf-ue", O_RDONLY | O_CLOEXEC);
    if (ue_netns < 0 || setns(ue_netns, CLONE_NEWNET))
        die("join lab UE");
    close(ue_netns);
    tun = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (tun < 0 || ioctl(tun, TUNSETIFF, &device) < 0)
        die("open lab UE TUN");
    if (sigaction(SIGTERM, &action, NULL) || sigaction(SIGINT, &action, NULL))
        die("signal setup");

    puts("ready");
    fflush(stdout);
    struct pollfd channels[2] = {{tun, POLLIN, 0}, {n3, POLLIN, 0}};
    while (!done) {
        if (poll(channels, 2, 100) <= 0)
            continue;
        for (int direction = 0; direction < 2; direction++) {
            if (!(channels[direction].revents & POLLIN))
                continue;
            for (int burst = 0; burst < 32; burst++) {
                unsigned char packet[1600];
                ssize_t length = read(channels[direction].fd, packet, sizeof(packet));
                ssize_t forwarded;
                if (length <= 0) {
                    if (length < 0 && errno != EAGAIN && errno != EINTR)
                        die("receive lab IP packet");
                    break;
                }
                if (direction == 0) {
                    if ((packet[0] >> 4) != 4)
                        continue;
                    put16(uplink + 2, length + uplink_length - 8);
                    struct iovec iov[] = {{uplink, uplink_length}, {packet, length}};
                    struct msghdr message = {.msg_iov = iov, .msg_iovlen = 2};
                    forwarded = sendmsg(n3, &message, MSG_DONTWAIT);
                } else {
                    unsigned int offset = gtp_header(packet, length, downlink);
                    if (!offset || offset >= (unsigned int)length || packet[offset] >> 4 != 4)
                        continue;
                    forwarded = write(tun, packet + offset, length - offset);
                }
                if (forwarded < 0) {
                    if (errno != EAGAIN && errno != ENOBUFS && errno != EINTR)
                        die("forward lab IP packet");
                    dropped[direction]++;
                } else
                    sent[direction]++;
            }
        }
    }
    printf("{\"uplink\":%llu,\"downlink\":%llu,\"uplink_adapter_drop\":%llu,"
           "\"downlink_adapter_drop\":%llu}\n",
           sent[0], sent[1], dropped[0], dropped[1]);
    close(n3);
    close(tun);
    return 0;
}
