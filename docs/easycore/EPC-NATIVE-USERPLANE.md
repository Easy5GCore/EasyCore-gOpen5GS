# Native EPC user plane

LTE user traffic crosses two GTP-U hops: the eNB sends S1-U to the SGW-U, and the SGW-U relays S5/S8-U to the UPF in its PGW-U role, which exchanges inner IP with SGi. The opt-in native backend now covers both hops. The SGW-U relays established bearers on Linux worker threads, and the UPF admits EPC default bearers into its existing native workers. The `socket` backend remains the default for both functions and the reference for every procedure. [Native UPF architecture](UPF-V2-ARCHITECTURE.md) · [Backend overview](USER-PLANE-ARCHITECTURE.md)

~~~mermaid
flowchart LR
    ENB["eNB S1-U"] --> SRP["SGW-U reuseport steering"]
    SRP --> R0["Relay workers glbx-relay-0 … N"]
    SRP --> SC["SGW-U control socket"]
    R0 --> PRP["UPF reuseport steering"]
    PRP --> F0["UPF workers glbx-fwd-0 … N"]
    F0 <--> SGI["SGi multiqueue TUN"]
    F0 --> R0
    R0 --> ENB
    R0 --> SX["Exception ring"]
    SX --> SO["Sxa and exception owner"]
    SC --> SO
    SO --> ST["Immutable TEID table"]
    ST --> R0
~~~

## Shared dataplane library

`lib/dataplane` holds the pieces the two functions share:

- the `performance` parser;
- the PFCP rule checks that decide what workers may forward;
- the open-addressed table index;
- the reuseport socket group, its classic BPF steering program, by TEID and inner flow or by TEID alone, and the batch send loop;
- the worker pool with CPU affinity, thread naming and the pause barrier;
- the single-producer rings.

The UPF uses the library with unchanged steering. Its socket group logs under the `sock` domain, and the start-up line names the steering mode. The library builds on every platform. The socket group and worker pool are built only on Linux.

Both functions check the GTP-U header the same way. Path management, End Markers, TEID 0 and malformed GTP-U headers reach the control socket. They then select a worker differently. [Socket group](../../lib/dataplane/socket-group.h) · [Worker pool](../../lib/dataplane/pool.h) · [Rings](../../lib/dataplane/ring.h)

- **UPF, by TEID and inner flow.** The program hashes the TEID with the inner IPv4 or IPv6 TCP/UDP tuple, so the flows of one PDU session spread across workers and each flow stays on one. A G-PDU whose inner packet has no such tuple, such as ICMP, ESP, GRE, a fragment or a packet whose length disagrees with the GTP-U header, goes to the control socket, because the UPF inspects the inner packet.
- **SGW-U, by TEID alone.** The program never reads the inner packet. Every G-PDU of a bearer, whatever it carries, reaches one relay worker and leaves in the order it arrived, as on the single-threaded reference path. Different bearers and UEs still spread across the workers.

The SGW-U first used the UPF's per-flow hash. One bearer's parallel TCP connections were then relayed by different workers on different CPUs and transmit queues, so the eNB received the tunnel's packets interleaved out of send order. Each connection stayed in order, no packet was lost and the headers were unchanged, yet some eNBs deliver far less when a tunnel's packets arrive interleaved from several CPUs. On one LTE handset at one location, on a combined 4G/5G base station with a 20 MHz band 48 LTE carrier and a 1,500-byte MTU, downlink speed tests measured 30 and 20 Mbit/s with four relay workers and 59 and 50 Mbit/s with one. An earlier four-worker test measured 15 Mbit/s. With four workers, the outer IPv4 identification of packets towards the eNB stepped backwards about 300 times per test. It never did with one worker or with the socket backend. The same base station's 5G gNB tolerated the UPF's per-flow spreading, so the UPF keeps it.

## SGW-U relay workers

SGW-C installs one uplink and one downlink PDR per EPS bearer. Each matches the local F-TEID, removes the outer GTP-U/UDP/IP header and forwards through a FAR that creates a GTP-U header for the peer. The compiler admits a PDR into the TEID table only when all of the following hold. Anything else keeps the reference path. [Compiler](../../src/sgwu/dataplane/state.c) · [3GPP TS 29.244, clause 5.2.1](https://www.etsi.org/deliver/etsi_ts/129200_129299/129244/18.06.00_60/ts_129244v180600p.pdf)

- The PDR and FAR belong to the session, and the TEID hash resolves the local TEID to this PDR.
- The direction is Access to Core or Core to Access. Indirect data forwarding is Access to Access and stays with the owner.
- The FAR action is exactly forward, with no buffered packets and no End Marker request. Idle bearers, whose FAR buffers and notifies, stay with the owner.
- The PDR has no QFI, QER, URR, UE IP address, framed route or packet filter. SGW-C installs none of these for an ordinary bearer.
- The FAR's outer header creation is plain GTP-U over IPv4 or IPv6 with a TEID, its address matches the peer node, and the node sends from the native socket group.

A worker reads a `recvmmsg` batch from its reuseport socket. It accepts a G-PDU with the plain 8-byte header or with a sequence number and no other optional field, looks up the TEID, writes a fresh 8-byte header with the remote TEID over the old one, and sends the batch with `sendmmsg` to the peer from its own socket. The worker sockets share the control socket's address, so peers see one GTP-U endpoint. The reference relay performs no inner-packet checks and neither do the workers. Extension headers, N-PDU numbers, path management, End Markers, Error Indications and unknown TEIDs go to the owner, which runs the inherited GTP-U handler on them. Once a batch defers one packet, the rest of the batch follows it into the 128-slot exception ring. The worker then waits for its ring to drain before relaying again, which keeps the bearer in order. [Relay workers](../../src/sgwu/dataplane/relay.c) · [3GPP TS 29.281, clause 5.1](https://www.etsi.org/deliver/etsi_ts/129200_129299/129281/18.02.00_60/ts_129281v180200p.pdf)

## Session changes and End Markers

The owner pauses all relay workers before it changes state for a Sxa establishment, modification or deletion, and when peer restoration removes sessions. It waits for active batches, runs any queued exceptions under the old rules, applies the request, rebuilds the TEID table, resumes the workers and then sends the response. A rejected modification that has already applied changes publishes the new table before the error response.

There are two End Marker cases. [3GPP TS 29.281, clause 7.3.2](https://www.etsi.org/deliver/etsi_ts/129200_129299/129281/18.02.00_60/ts_129281v180200p.pdf)

**Path switch.** During an S1 or X2 handover with an SGW-U path switch, the SGW-C asks the SGW-U to send End Markers on the old downlink path. The owner sends them after the workers have paused and drained. It first waits up to 10 ms for each worker socket's unsent data to leave, read with `SIOCOUTQ`. With transmit queues chosen per CPU, a G-PDU sent earlier from a worker's CPU could otherwise leave after an End Marker sent from the owner's CPU. The UPF does the same before the End Markers an SMF requests.

**Relayed End Marker.** When the PGW-U sends an End Marker toward the eNB, the BPF program directs it to the control socket like any other non-G-PDU. The owner holds the marker while the workers keep forwarding, and each held marker takes a new epoch. A worker that finds its socket empty records the newest epoch it read before that receive. An idle worker, with an empty socket, no batch in progress and a drained exception ring, also counts as having passed. Once every worker has passed the marker's epoch, the owner:

1. relays the exceptions read before the marker;
2. pauses the workers;
3. waits for their transmit queues;
4. sends the marker.

The owner never relays G-PDUs itself and never pauses forwarding while it waits. A marker still held after 20 ms is sent with a warning.

Packets already in kernel socket queues when a modification arrives are relayed under the new rules after the response. The single-threaded reference has the same window between its PFCP and GTP-U sockets.

## UPF as PGW-U

The UPF compiler now admits EPC default bearers. SMF installs them with QFI 0 and with a QER only when the APN-AMBR is set. A missing QER means no native rate limit, and a QER must still have QFI 0, open gates and no GBR. The uplink PDR's UE IP address is accepted when it is a source address matching the session's IPv4 lease or IPv6 /64, with no choose or prefix-delegation flags. Workers then send the plain 8-byte G-PDU header, as the reference does when there is no QFI. Dedicated bearers with packet filters, GBR bearers, idle buffering and indirect tunnels stay with the owner. [UPF compiler](../../src/upf/dataplane/state.c)

## SGW-U configuration

Merge the `performance` mapping into the existing `sgwu` stanza. The native backend needs Linux and exactly one GTP-U bind, which S1-U and S5/S8-U share in the shipped configuration.

~~~yaml
sgwu:
  performance:
    backend: native
    workers: 4
    cpu_affinity: [12, 13, 14, 15]
    receive_batch: 16
    transmit_batch: 16
    receive_buffer: 0
    transmit_buffer: 0
    transmit_wait_us: 2000
~~~

| Setting | Behaviour |
| --- | --- |
| `backend` | `socket`, the default, or `native`. |
| `workers` | 1–32. When omitted, an affinity list supplies the count. Without a list, the SGW-U selects up to four workers from its effective CPU mask, as the UPF does. |
| `cpu_affinity` | Optional list of distinct CPU IDs, one per worker when the count is explicit. |
| `receive_batch`, `transmit_batch` | 1–32, default 16. Native only. |
| `receive_buffer`, `transmit_buffer` | Requested bytes per GTP-U socket, up to 16 MiB. Zero keeps the Linux default. Applies to the control socket and each worker socket. |
| `transmit_wait_us` | 0–100000, default 2000. Native only. How long one worker transmit call waits for send buffer space before it drops the rest of its batch. 0 drops at once, as before. |

With `backend: socket`, the SGW-U ignores `workers`, `cpu_affinity`, `transmit_wait_us`, `receive_batch` and `transmit_batch` and logs one warning. They are still checked for valid values. To compare backends, change only the `backend` line.

A successful start logs `SGW-U GTP-U socket group` with `steering by TEID`, and `SGW-U native relay backend` with the worker count, batch sizes and transmit wait. Worker threads are named `glbx-relay-0` and up. To roll back, select `backend: socket`. Removing the native settings silences the startup warning.

### Transmit backpressure

A worker owns its GTP-U socket and sends a batch with `sendmmsg()`. When the socket's send buffer is full, because the datagrams already sent still wait in the qdisc or the NIC ring, the kernel refuses the call with `EAGAIN`. The worker then waits until Linux reports the socket writable again, which is when half the send buffer is free, and sends the rest of the batch in its original order. One transmit call waits at most `transmit_wait_us` in total. Whatever is still unsent then is dropped and counted, and the socket counts as congested: until a datagram leaves, a full buffer drops at once instead of waiting again, so a stuck interface costs one wait. A signal that interrupts a call is retried. A datagram the kernel refuses on its own, such as one over the path MTU, is skipped.

The worker keeps no queue of its own. While it waits, new G-PDUs stay in its receive socket's buffer, which `receive_buffer` bounds, so packet order within a bearer is kept and memory stays bounded. Under sustained overload of the egress link, the queue moves from the send buffer to the receive buffer: the added delay is at most the receive buffer divided by the egress rate, and the kernel drops what does not fit there (`UdpRcvbufErrors`). Before this change a worker dropped the rest of the batch on the first `EAGAIN`, which turned a sub-millisecond burst at the NIC into a burst of lost G-PDUs.

### Counters

Each worker logs its counters at shutdown, and once every 10 seconds the SGW-U warns about a worker that had to drop datagrams it could not send, with how often the buffer was full and how many waits ran out. With a `metrics` server in the `sgwu` section, the counters are exported per worker, labelled `worker`:

~~~yaml
sgwu:
  metrics:
    server:
      - address: 127.0.0.6
        port: 9090
~~~

| Metric | Meaning |
| --- | --- |
| `globex5gs_sgwu_relay_uplink_packets`, `_downlink_packets`, `_uplink_bytes`, `_downlink_bytes` | Relayed G-PDUs and payload bytes by direction. |
| `globex5gs_sgwu_relay_exception_packets` | Packets handed to the reference path. |
| `globex5gs_sgwu_relay_drops` | Every packet a worker lost, transmit drops included. |
| `globex5gs_sgwu_relay_receive_batches`, `_transmit_batches` | Receive and `sendmmsg()` calls. |
| `globex5gs_sgwu_relay_transmit_attempts` | Datagrams offered for sending. |
| `globex5gs_sgwu_relay_transmit_sent` | Datagrams the kernel accepted. |
| `globex5gs_sgwu_relay_transmit_eagain` | Calls that found the send buffer full. |
| `globex5gs_sgwu_relay_transmit_eintr` | Calls or waits a signal interrupted. |
| `globex5gs_sgwu_relay_transmit_waits`, `_wait_timeouts` | Waits for buffer space, and those that ran out. |
| `globex5gs_sgwu_relay_transmit_errors` | Datagrams the kernel refused on their own. |
| `globex5gs_sgwu_relay_transmit_drops` | Datagrams not sent, errors included. |

~~~bash
curl -fsS http://127.0.0.6:9090/metrics | grep '^globex5gs_sgwu_relay_transmit'
~~~

`transmit_eagain` with no `transmit_drops` is backpressure that the wait absorbed. Rising `transmit_wait_timeouts` and `transmit_drops` mean the egress stayed full for longer than `transmit_wait_us`; check the qdisc and NIC with `tc -s qdisc` and `ethtool -S`. Without a metrics server the shutdown log and the warnings still report them.

## Remaining limits

- Steering hashes the TEID alone, so one bearer, however many flows it carries, uses one relay worker. More workers add capacity across bearers and UEs, not within one bearer. Hardware RSS on the outer UDP tuple can still put all ingress on one receive queue.
- Each Sxa change pauses every worker and rebuilds the whole table. A large number of bearers or a high signalling rate will need incremental publication.
- A relayed End Marker waits until every worker has found its socket empty. Under load that keeps a worker's socket full for 20 ms, the marker is sent with a warning and may precede G-PDUs still queued on that socket.
- G-PDUs with extension headers or an N-PDU number use the owner path. A configuration with more than one GTP-U bind, such as separate IPv4 and IPv6 listeners, fails native startup.
- In the UPF, a fragmented datagram goes to the control socket while unfragmented packets of the same flow go to a worker, so the two can leave out of order relative to each other. The SGW-U keeps both on the bearer's worker.

## Validation

Recorded on 2026-12-18 at commit `798925cc3`, on base `2c5579575`. Release builds and an AddressSanitizer and UBSan debug build used Meson and Ninja in an Ubuntu 22.04.5 container with no network. The host was a shared two-socket Xeon E5-2670 v2 with 16 cores, no SMT and Linux `7.0.0-44-generic`. Each integration test ran in its own network, mount and PID namespaces with a tmpfs MongoDB and synthetic subscribers.

| Check | Result |
| --- | --- |
| All 26 Meson tests, socket backends | Release: 25 passed. `eir-n5g` failed at the AMF connect and passed 3 of 3 repetitions. Sanitizer: 25 passed and no sanitizer reports. `vonr` hit the 90-second limit and passed on repetition in 35 seconds. |
| Native SGW-U and UPF, 4 workers each, 14 suites | Sanitizer: all passed with no sanitizer reports. Release: 13 passed. `transfer-error` failed at the AMF connect. The suites are `attach`, `handover-epc`, `volte`, `csfb`, `dns`, `310014`, `eir-4g`, `non3gpp`, `registration`, `handover-5gc`, `slice`, `vonr`, `transfer` and `transfer-error`. |
| `sgwu-unit` | Covers the bearer relay rules in seven tests and 300 TEIDs in one index. A loopback relay queues 160 G-PDUs, hands over an End Marker and checks that every G-PDU reaches the eNB before it. Other tests cover the shared `performance` parser, including the backend switch, index probing with colliding keys, the batch send loop and steering in both fallback modes. The TEID-only steering checks below were added later. |
| Known baseline failure | `vonr`, `transfer-error` and `eir-n5g` intermittently fail because the fixed 3-second test startup wait expires before the AMF listens on NGAP. In the earlier run, the frozen base build failed 3 of 6 repetitions, all with the same SCTP refusal. |
| Flow order, `worker-order.csv` | Pass through native SGW-U and UPF: no reordering, duplicates or invalid packets. |

The sanitizer runs set ASan's `use_sigaltstack=0`, because this GCC 11 runtime fails its own stack check when a thread exits on this kernel. They also suppressed LeakSanitizer reports from freeDiameter's `libfdproto` and `libfdcore`, whose startup dictionary allocations are never freed. Neither change hides an error in EasyCore-gOpen5GS code.

The native Meson runs used `n6_steering: kernel`, because the unprivileged test user cannot load the fixed steering program on this host. The benchmark runs used `fixed`. The test procedures send ICMP, which reached the SGW-U relay workers through the TEID fallback and now reaches them by TEID.

### Throughput

The EPC fixture attached one IPv4v6 UE with one default bearer and sent UDP inside S1-U from pinned endpoint threads on CPUs 4–7. The UPF control thread ran on CPU 2, the SGW-U control thread on CPU 3, UPF workers on CPUs 8–11 and SGW-U relay workers on CPUs 12–15. Inner packets were 1,400 or 64 bytes of IP. Each GTP-U hop adds 36 bytes of outer IPv4, UDP and 8-byte GTP-U header. Runs A, B and C ran back to back with `worker-scaling.csv`, the same adapter and default batch settings.

- A: socket SGW-U and socket UPF.
- B: socket SGW-U and native UPF with 4 workers.
- C1, C2, C4: native SGW-U with 1, 2 or 4 relay workers and native UPF with 4 workers.

Sent and delivered rates are per direction in thousands of packets per second, with loss against packets sent. p99 is one-way latency in milliseconds. SGW-U CPU is the sum of its threads over the sample.

| Case | Dir | Inner B | Flows | A sent / delivered (loss) | A p99 | A SGW-U CPU % | C4 sent / delivered (loss) | C4 p99 | C4 SGW-U CPU % |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `ul_one_flow` | up | 1400 | 1 | 73.4 / 31.8 (57%) | 7.3 | 75 | 53.3 / 47.6 (10.8%) | 6.1 | 71 |
| `dl_one_flow` | down | 1400 | 1 | 38.3 / 19.4 (49%) | 40.7 | 76 | 38.7 / 36.0 (7.1%) | 17.8 | 63 |
| `ul_16_flows` | up | 1400 | 16 | 38.1 / 14.0 (63%) | 14.2 | 76 | 39.2 / 36.6 (6.8%) | 16.1 | 111 |
| `dl_16_flows` | down | 1400 | 16 | 26.6 / 15.6 (41%) | 50.9 | 75 | 27.4 / 27.4 (0.1%) | 9.8 | 101 |
| `duplex_16_flows` | up | 1400 | 16 | 105.9 / 24.4 (77%) | 7.0 | 76 | 50.4 / 47.0 (6.7%) | 6.8 | 216 |
| `duplex_16_flows` | down | 1400 | 16 | 89.8 / 8.9 (90%) | 31.8 | 76 | 55.5 / 51.0 (8.2%) | 26.7 | 216 |
| `ul_64_flows` | up | 1400 | 64 | 105.8 / 34.4 (67%) | 5.2 | 76 | 30.8 / 30.8 (0.1%) | 5.6 | 104 |
| `dl_64_flows` | down | 1400 | 64 | 28.6 / 15.4 (46%) | 41.8 | 75 | 29.2 / 29.2 (0.2%) | 5.8 | 106 |
| `ul_small_packets` | up | 64 | 16 | 40.8 / 16.5 (60%) | 26.7 | 76 | 33.4 / 33.4 (0.0%) | 7.9 | 106 |
| `dl_small_packets` | down | 64 | 16 | 30.4 / 16.9 (45%) | 46.0 | 75 | 60.4 / 60.4 (0.0%) | 6.1 | 129 |

These runs predate TEID-only SGW-U steering. The C4 rows with one session and several flows spread that session across the four relay workers, which a bearer no longer does. Its relay capacity is now one worker's, as in C1.

The socket SGW-U thread was saturated in every A and B case and lost 41–90% of the traffic sent to it. With four relay workers, multi-flow loss fell to 0–8% and spread across all workers. Bidirectional delivery rose from 33,000 to 98,000 packets per second. Where the sent rates matched within 4%, 16-flow downlink loss fell from 41% to 0.1%, 16-flow uplink from 63% to 6.8% and one-flow downlink from 49% to 7.1%. A single flow uses one relay worker and one UPF worker, so one-flow results depend on single-core speed. One relay worker (C1) delivered 44,400 packets per second uplink and 40,100 downlink for one flow with 1–4% loss. A delivered 31,800 and 19,400.

The generator was the ceiling for C4. Its pinned sender reached 27,000–60,000 packets per second per direction, against targets of 115,000–357,000, and its rate varied between back-to-back runs. Treat near-zero loss as headroom rather than as capacity. On loopback, Linux charges each sending thread for the receiver's kernel path. The median SGW-U CPU per delivered 1,400-byte packet was 39 µs in A and 29–31 µs in B, C1, C2 and C4. B used the socket SGW-U, so this fixture does not separate the per-packet cost of the two backends. The gain comes from running relay workers in parallel. Hardware NIC, RSS and physical eNB throughput remain unmeasured.

### Rerun after the review fixes

The same CPU layout ran again at `798925cc3` on a host with a load average near 3 from other work. The generators offered 49,000–115,000 packets per second per direction and varied by up to 40% between rounds, so these rates do not compare with the table above.

- **5G, native UPF with 4 workers, base against candidate in two alternating rounds.** UPF worker CPU per forwarded packet averaged 32.6 and 30.9 µs for the base and 29.9 and 29.6 µs for the candidate. Neither reordered packets. The shared index and send loop show no regression.
- **EPC, `worker-scaling.csv`.** A lost 44–89% across the nine cases, and C4 lost 6–45%, less in every case.
- **EPC TCP, one flow for 3 seconds, unshaped.** A carried 169 Mbit/s uplink and 285 downlink. C4 carried 187 and 257.
- **EPC TCP, one flow for 15 seconds, UE uplink shaped to 20 Mbit/s with 20 ms of delay.** Both A and C4 carried 19.1 Mbit/s uplink with no retransmissions.

### TEID-only SGW-U steering

Recorded on 2026-12-19 on base `ee64bd60b` with a debug build in the same Ubuntu 22.04.5 container and namespace runner.

| Check | Result |
| --- | --- |
| All 8 unit suites | Passed. `sgwu-unit` opens a TEID-only group. For one TEID, 64 TCP and 64 UDP flows over each of IPv4 and IPv6, ICMP, ICMPv6, ESP, IPv4 and IPv6 fragments, an inner length mismatch, a non-IP inner packet, a sequence number and a valid extension header all reach one worker. 64 TEIDs reach all four workers. Path management, End Markers, Error Indications, TEID 0, GTP' and GTPv2 headers, GTP-U length mismatches, a short header and an oversized extension header reach the control socket. The flow-mode tests also check IPv6 and TCP spreading. |
| Relay order | The loopback relay sends 160 G-PDUs of one tunnel, each with its own inner flow, through two workers and checks that they reach the eNB in send order. It passes with TEID-only steering. With the earlier flow steering it failed 3 of 3 runs, with 41–50 packets arriving after a later one. |
| UPF steering program | For 1, 4 and 32 workers and either unsteerable fallback, the generated flow-mode program is instruction for instruction the base's. The TEID-only program has 115 instructions. |
| Native SGW-U and UPF, 4 workers each | `attach`, `handover-epc`, `volte`, `csfb`, `dns`, `non3gpp`, `transfer`, `registration` and `handover-5gc` passed. `registration` first failed at start-up, the known baseline failure, and then passed 3 of 3 repetitions. |
