/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include "sgwu/context.h"
#include "sgwu/dataplane/relay.h"
#include "glbx-dataplane.h"
#include "core/abts.h"

#include <poll.h>

abts_suite *test_sgwu_relay(abts_suite *suite);

#define WORKERS 2
/* Small enough to stay queued on one default-sized socket buffer. */
#define BURST 160
#define DL_TEID 0x102
#define ENB_TEID 0x202

/* A native SGW-U relay on loopback with one downlink tunnel: G-PDUs sent
 * by the PGW socket to DL_TEID reach the eNB socket with ENB_TEID. */
typedef struct relay_lab_s {
    ogs_socknode_t *node;
    ogs_sock_t *workers[WORKERS];
    int pgw, enb;
    sgwu_sess_t sess;
    ogs_pfcp_pdr_t pdr;
    ogs_pfcp_far_t far;
    ogs_gtp_node_t gnode;
    uint32_t teid;
} relay_lab_t;

static unsigned int exceptions;

static void count_exception(const uint8_t *packet, unsigned int length,
        const ogs_sockaddr_t *peer)
{
    exceptions++;
}

/* A loopback UDP socket on an ephemeral port, its address in addr. */
static int open_peer(ogs_sockaddr_t *addr)
{
    socklen_t length = sizeof(addr->sin);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    memset(addr, 0, sizeof(*addr));
    addr->sin.sin_family = AF_INET;
    addr->sin.sin_addr.s_addr = htobe32(INADDR_LOOPBACK);
    if (fd < 0 || bind(fd, &addr->sa, sizeof(addr->sin)) != 0 ||
            getsockname(fd, &addr->sa, &length) != 0) {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    return fd;
}

static bool open_group(relay_lab_t *lab)
{
    uint16_t port;

    for (port = 36152 + (getpid() % 1000); port < 38000; port += 7) {
        ogs_sockaddr_t *addr = NULL;

        if (ogs_getaddrinfo(&addr, AF_INET, "127.0.0.1", port, 0) != OGS_OK)
            return false;
        lab->node = ogs_socknode_new(addr);
        if (!lab->node)
            return false;
        if (glbx_dp_socket_group_open(lab->node, WORKERS, lab->workers,
                    GLBX_DP_STEER_BY_TEID, GLBX_DP_UNSTEERABLE_BY_TEID,
                    "Relay test") == OGS_OK)
            return true;
        ogs_socknode_free(lab->node);
        lab->node = NULL;
    }
    return false;
}

static bool open_lab(relay_lab_t *lab)
{
    glbx_dp_io_config_t *io = &sgwu_self()->io;
    ogs_sockaddr_t pgw;

    memset(lab, 0, sizeof(*lab));
    lab->enb = open_peer(&lab->gnode.addr);
    lab->pgw = open_peer(&pgw);
    if (lab->enb < 0 || lab->pgw < 0 || !open_group(lab))
        return false;

    /* The SGW-C's downlink relay: S5/S8-U in, GTP-U out to the eNB. */
    lab->sess.pfcp.obj.type = OGS_PFCP_OBJ_SESS_TYPE;
    lab->gnode.sock = lab->node->sock;
    lab->far.dst_if = OGS_PFCP_INTERFACE_ACCESS;
    lab->far.apply_action = OGS_PFCP_APPLY_ACTION_FORW;
    lab->far.outer_header_creation.gtpu4 = 1;
    lab->far.outer_header_creation.teid = ENB_TEID;
    lab->far.outer_header_creation.addr = lab->gnode.addr.sin.sin_addr.s_addr;
    lab->far.gnode = &lab->gnode;
    ogs_list_add(&lab->sess.pfcp.far_list, &lab->far);
    lab->pdr.obj.type = OGS_PFCP_OBJ_PDR_TYPE;
    lab->pdr.sess = &lab->sess.pfcp;
    lab->pdr.src_if = OGS_PFCP_INTERFACE_CORE;
    lab->pdr.far = &lab->far;
    lab->pdr.f_teid_len = 9;
    lab->pdr.f_teid.ipv4 = 1;
    lab->pdr.f_teid.teid = DL_TEID;
    lab->pdr.outer_header_removal_len = 1;
    lab->pdr.outer_header_removal.description =
        OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;
    ogs_list_add(&lab->sess.pfcp.pdr_list, &lab->pdr);
    lab->teid = DL_TEID;
    ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &lab->teid,
            sizeof(lab->teid), &lab->pdr.obj);
    ogs_list_add(&sgwu_self()->sess_list, &lab->sess);

    io->native = true;
    io->workers = WORKERS;
    io->receive_batch = 16;
    io->transmit_batch = 16;
    exceptions = 0;
    return sgwu_native_start(lab->workers, lab->node->sock,
            count_exception) == OGS_OK;
}

static void close_lab(relay_lab_t *lab)
{
    sgwu_native_stop();
    glbx_dp_socket_group_close(lab->workers, WORKERS);
    if (lab->node)
        ogs_socknode_free(lab->node);
    if (lab->teid)
        ogs_hash_set(ogs_pfcp_self()->object_teid_hash, &lab->teid,
                sizeof(lab->teid), NULL);
    if (lab->sess.pfcp.obj.type)
        ogs_list_remove(&sgwu_self()->sess_list, &lab->sess);
    if (lab->enb >= 0)
        close(lab->enb);
    if (lab->pgw >= 0)
        close(lab->pgw);
    memset(&sgwu_self()->io, 0, sizeof(sgwu_self()->io));
}

/* A G-PDU carrying an IPv4 UDP datagram. The source port picks the flow
 * and the IP identification numbers the packet. */
static bool send_gpdu(relay_lab_t *lab, uint16_t source_port,
        uint16_t number)
{
    uint8_t packet[OGS_GTPV1U_HEADER_LEN + 28] = {
        OGS_GTP2_VERSION_1 << 5 | OGS_GTPU_FLAGS_PT, OGS_GTPU_MSGTYPE_GPDU,
        0, 28, DL_TEID >> 24, (DL_TEID >> 16) & 0xff, (DL_TEID >> 8) & 0xff,
        DL_TEID & 0xff,
        0x45, 0, 0, 28, 0, 0, 0, 0, 64, IPPROTO_UDP, 0, 0,
        192, 0, 2, 1, 10, 30, 100, 2,
    };
    uint8_t *ip = packet + OGS_GTPV1U_HEADER_LEN;
    uint8_t *udp = ip + 20;

    ip[4] = number >> 8;
    ip[5] = number & 0xff;
    udp[0] = source_port >> 8;
    udp[1] = source_port & 0xff;
    udp[3] = 53;
    udp[5] = 8;
    return sendto(lab->pgw, packet, sizeof(packet), 0, &lab->node->addr->sa,
            ogs_sockaddr_len(lab->node->addr)) == sizeof(packet);
}

static ogs_pkbuf_t *end_marker(void)
{
    ogs_gtp2_header_desc_t header = {.type = OGS_GTPU_MSGTYPE_END_MARKER};
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, OGS_GTPV1U_5GC_HEADER_LEN);

    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_GTPV1U_5GC_HEADER_LEN);
    ogs_gtp2_encapsulate_header(&header, pkbuf);
    return pkbuf;
}

typedef struct arrivals_s {
    unsigned int before, after;
    bool marker;
    /* G-PDUs that reached the eNB after one sent later. */
    unsigned int reordered;
    unsigned int last;
} arrivals_t;

/* Run the owner's event loop and read what reaches the eNB, until the End
 * Marker has arrived and the line has stayed quiet a while. */
static void run_owner(relay_lab_t *lab, arrivals_t *seen)
{
    ogs_time_t deadline = ogs_get_monotonic_time() + ogs_time_from_sec(3);
    ogs_time_t quiet = 0;

    memset(seen, 0, sizeof(*seen));
    while (ogs_get_monotonic_time() < deadline) {
        uint8_t packet[256];
        ssize_t length;

        ogs_pollset_poll(ogs_app()->pollset, ogs_time_from_msec(1));
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);
        while ((length = recv(lab->enb, packet, sizeof(packet),
                        MSG_DONTWAIT)) >= OGS_GTPV1U_HEADER_LEN) {
            unsigned int number;

            if (packet[1] == OGS_GTPU_MSGTYPE_END_MARKER) {
                seen->marker = true;
                quiet = ogs_get_monotonic_time() + ogs_time_from_msec(100);
                continue;
            }
            if (seen->marker)
                seen->after++;
            else
                seen->before++;
            /* The relay replaces the header with a plain 8-byte one. */
            if (length < OGS_GTPV1U_HEADER_LEN + 6)
                continue;
            number = packet[OGS_GTPV1U_HEADER_LEN + 4] << 8 |
                packet[OGS_GTPV1U_HEADER_LEN + 5];
            if (seen->before + seen->after > 1 && number < seen->last)
                seen->reordered++;
            seen->last = number;
        }
        if (seen->marker && ogs_get_monotonic_time() >= quiet)
            break;
    }
}

/* G-PDUs still queued on the worker sockets when the End Marker arrives
 * reach the eNB before it. TS 29.281 clause 7.3.2. They carry many inner
 * flows of one tunnel and arrive in the order they were sent. */
static void test_marker_follows_queued(abts_case *tc, void *data)
{
    relay_lab_t lab;
    arrivals_t seen;
    unsigned int i, sent = 0;

    if (!open_lab(&lab)) {
        ABTS_FAIL(tc, "Cannot start a loopback SGW-U relay");
        close_lab(&lab);
        return;
    }
    /* Paused workers leave the burst queued on their sockets. */
    sgwu_native_before_update();
    for (i = 0; i < BURST; i++)
        sent += send_gpdu(&lab, 40000 + i, i);
    sgwu_native_hold_end_marker(&lab.pdr, end_marker());
    sgwu_native_after_update();

    run_owner(&lab, &seen);
    ABTS_INT_EQUAL(tc, BURST, sent);
    ABTS_TRUE(tc, seen.marker);
    ABTS_INT_EQUAL(tc, BURST, seen.before);
    ABTS_INT_EQUAL(tc, 0, seen.after);
    ABTS_INT_EQUAL(tc, 0, seen.reordered);
    ABTS_INT_EQUAL(tc, 0, exceptions);
    close_lab(&lab);
}

/* With nothing queued, a held End Marker leaves at once. */
static void test_marker_idle(abts_case *tc, void *data)
{
    relay_lab_t lab;
    arrivals_t seen;
    ogs_time_t start;

    if (!open_lab(&lab)) {
        ABTS_FAIL(tc, "Cannot start a loopback SGW-U relay");
        close_lab(&lab);
        return;
    }
    start = ogs_get_monotonic_time();
    sgwu_native_hold_end_marker(&lab.pdr, end_marker());
    run_owner(&lab, &seen);
    ABTS_TRUE(tc, seen.marker);
    ABTS_INT_EQUAL(tc, 0, seen.before + seen.after);
    /* Released by the workers' state, not by the 20 ms hold limit. */
    ABTS_TRUE(tc, ogs_get_monotonic_time() - start <
            ogs_time_from_msec(100) + ogs_time_from_msec(15));
    close_lab(&lab);
}

abts_suite *test_sgwu_relay(abts_suite *suite)
{
    ogs_app_context_init();
    /* The relay's per-worker counters, as the daemon's defaults allow */
    ogs_app()->metrics.max_specs = 64;
    ogs_metrics_context_init();
    ogs_app()->pool.nf = 8;
    ogs_app()->pool.sess = 8;
    ogs_app()->timer_mgr = ogs_timer_mgr_create(16);
    ogs_app()->pollset = ogs_pollset_create(16);
    ogs_pfcp_context_init();
    sgwu_context_init();

    suite = ADD_SUITE(suite)
    abts_run_test(suite, test_marker_follows_queued, NULL);
    abts_run_test(suite, test_marker_idle, NULL);

    sgwu_context_final();
    ogs_pfcp_context_final();
    ogs_metrics_context_final();
    ogs_app_context_final();
    return suite;
}
