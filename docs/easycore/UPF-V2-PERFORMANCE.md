# Native UPF v2 engineering record

This is the Phase 0.8 validation record. Native UPF development started from `b1ab674d935fcf91d8a2d2b92c9b56ddb6124a9b` on `multithreaded-upf` and was integrated into `main` through `6eaede5aa`. The native backend is experimental. The socket backend remains the default while QoS, rule coverage, session transitions and hardware performance are being qualified. [Architecture and continuation checklist](UPF-V2-ARCHITECTURE.md) · [Lab deployment](UPF-V2-DEPLOYMENT.md)

## Starting point

The development environment was Ubuntu 22.04 on x86-64 WSL2, kernel `6.18.33.2-microsoft-standard-WSL2`. It exposed 16 guest CPUs in one virtual NUMA domain. No systemd UPF service or standing UPF process was visible in this environment. The operational core and physical NIC/RAN were outside the test scope. N3 used namespace loopback and N6 a veth peer. Physical IRQ and NIC RSS scaling, hardware PMU counters and bare-metal NUMA locality could not be measured here.

The unmodified Phase 0.7 release replay used factory session processing with 16/16 batching, one N3 receive socket and one TUN descriptor. In a four-second, single-session high-load case one forwarding thread used about four CPU seconds and the other process thread was effectively idle. Uplink losses were visible in UDP receive-buffer errors and downlink losses at the TUN queue. With a matched 20 Gbps synthetic UE and session AMBR, the 64-flow case requested 4 Gb/s. Its generator sent approximately 3.75 Gb/s uplink and 3.40 Gb/s downlink. The reference delivered 1.196 and 1.137 Gb/s respectively. This extends the Phase 0.7 measurements with the same fixture used for the native comparison. [Phase 0.7 profiling and baseline](PERFORMANCE.md)

The frozen reference executable SHA-256 was `20f1d4aa0d454a4842660d23ecc0cb5baef2c75ddea229a33edf7c551d82b954`. The Phase 0.8 release was built with GCC/G++ 11.4.0, Meson 0.61.2 and Ninja 1.10.1. Its executable SHA-256 was `f8dce158f450102373bdbeae753551fc6f9376300459d4f519e8f55f8cf85360` and ELF build ID `d9c1785351c782f9a5d466ab78b2c3458abfd592`. The staged and private installations succeeded. The installed ELF had the same build ID and reported EasyCore-gOpen5GS v2.8.0. Its SHA-256 differs after Meson adjusts the installation RPATH. Starting that installed ELF in a private namespace exposed the fixed steering marker and two pinned native workers. The installed diagnostic observed its build ID, two TUN descriptors and three N3 sockets, including the control socket.

## What was replaced and retained

The native engine replaces the mandatory event-loop route for eligible established-session unicast. Workers independently receive on N3, validate and resolve compiled rules, forward on N6, read multiqueue TUN input and build and send N3 packets. Packet storage and the ordinary I/O batch belong to the worker. The owner retains the existing PFCP FSM and protocol state, reports, TUN policy ownership, and exception forwarding. A PFCP update still pauses the worker batches, merges outstanding usage, and compiles replacement state. [State publication and ownership](UPF-V2-ARCHITECTURE.md#state-publication-and-accounting)

The N3 reuseport module was also tested independently with IPv4 and IPv6 outer UDP, four worker sockets, one outer flow and one TEID. Each of the four workers received 32 of 128 distinct inner flows. The standalone IPv4/IPv6 TUN probe demonstrated fixed queue selection across reverse traffic, and fragments shared a deterministic queue. These tests establish queue selection independently of throughput.

## Ordering regression and correction

In the initial live test with kernel TUN queue learning, one downlink flow moved between two workers during a single case and 377 received packets were observed out of order. The effect reproduced on a second two-worker run and on four and eight workers. A standalone TUN probe reproduced the queue move after reverse traffic and another move after the learned entry expired.

The final release used fixed N6 eBPF steering. The same two-worker regression sent uplink training traffic, then ran a seven-second single downlink flow. One worker emitted 645,529 received packets with zero observed reordering, duplicates or invalid packets. The four-worker rerun delivered 663,641 on one worker with the same outcome. The following sixteen-flow duplex case also saw zero reordering in both configurations. The lab validated the required capability mask and observed the configured number of TUN descriptors. The result covers steady eligible IP traffic. Handover, TEID reuse and exceptional packets arriving across different kernel queues are separate cases. [Linux TUN queue selection](https://github.com/torvalds/linux/blob/v6.18/drivers/net/tun.c#L355-L493)

## Measured single-session scaling

The final 1, 2, 4 and 8 worker sweep completed 36 UDP cases without observed reordering. All configured workers forwarded traffic in the corresponding multi-flow cases. This table reports received inner IP throughput for the separate four-second UL and DL 64-flow cases with a requested load of 4 Gb/s and 1,400-byte packets.

| Backend and workers | Uplink delivered | Downlink delivered |
| --- | ---: | ---: |
| Phase 0.7 socket reference | 1.196 Gb/s | 1.137 Gb/s |
| Native 1 worker | 1.235 Gb/s | 1.135 Gb/s |
| Native 2 workers | 2.496 Gb/s | 2.423 Gb/s |
| Native 4 workers | 1.761 Gb/s | 1.821 Gb/s |
| Native 8 workers | 1.679 Gb/s | 1.542 Gb/s |

Two workers delivered 2.02 times the one-worker uplink result and 2.14 times its downlink result, with 17.39% uplink loss and 14.71% downlink loss at that offered load. The eight-worker generator sent only 149,888 uplink and 137,672 downlink packets/s and all reached the receiver. Its lower offered rate prevents a conclusion about the maximum forwarding capacity at four or eight workers. Additional guest participants also compete for the same underlying CPU and memory. A separate four-worker sixteen-flow duplex run delivered 1.254 Gb/s uplink and 1.288 Gb/s downlink with 11.12 combined UPF CPU seconds during the four-second offered load. [Offered and delivered rates by worker count](performance/upf-v2-scaling.svg)

At 64 inner bytes and about 200,000 packets/s sent, two workers delivered about 173,650 packets/s uplink and 188,834 downlink. One native worker delivered 93,765 and 109,633 packets/s at the same requested load. The validated lab used the standard 1,400-byte UE MTU. Jumbo operation remains unqualified.

### TCP application goodput

The TCP test used the native UE TUN adapter, one configured PDU session and an independent LAN endpoint. Figures are received application Mb/s from iperf3.

| UPF | One flow UL / DL | Sixteen flows UL / DL |
| --- | ---: | ---: |
| Phase 0.7 socket reference | 478.2 / 808.1 | 393.3 / 603.5 |
| Native 1 worker | 583.2 / 1,168.8 | 543.9 / 713.7 |
| Native 4 workers | 739.4 / 986.3 | 565.6 / 1,067.4 |

The separate TCP adapter contributes processing and retransmissions. These short runs characterize the test setup and show different results by direction. [Sanitized measurements](performance/phase08-results.csv)

The final four-worker single-flow UDP ramp requested 1, 2, 4, 5, 6, 8 and 10 Gb/s in both directions. All fourteen cases completed without observed reordering. At the 10 Gb/s request, the generator sent 3.485 Gb/s uplink and 3.368 Gb/s downlink and the receiver saw 1.325 and 1.151 Gb/s respectively. At the 6 Gb/s request the receiver saw 1.207 Gb/s uplink and 1.238 Gb/s downlink. Neither request supplied its nominal rate. [Sanitized measurements](performance/phase08-results.csv)

### Sixty-second duplex soak

With four workers and sixteen flows through one PDU session, the UPF delivered 669.481 Mb/s uplink and 671.976 Mb/s downlink. Uplink loss was 0.36780%, consistent with 13,240 namespace UDP receive-buffer errors. Downlink loss, observed reordering, worker drops and accounting stalls were zero. The session released normally at the end. Worker CPU utilisation over the sampled interval was 45.81%, 43.87%, 46.20% and 50.30% of a logical CPU. Total process CPU time was 114.59 seconds. End-of-run RSS and the process high-water mark both read 35,432 KiB.

| One-way latency sample | p50 | p95 | p99 | Maximum sampled |
| --- | ---: | ---: | ---: | ---: |
| Uplink | 0.304 ms | 1.919 ms | 4.341 ms | 91.848 ms |
| Downlink | 0.317 ms | 2.699 ms | 5.387 ms | 36.141 ms |

The latency includes endpoint and guest scheduling. This is a sixty-second functional and stability run at sub-target load.

### CPU profiles and remaining serialization

Software CPU-clock samples at the same one-flow, 115,000 packets/s requested load showed `_raw_spin_unlock_irqrestore` as the largest sampled kernel symbol in both implementations. It represented 49.70% uplink and 45.03% downlink of the reference profile, and 51.93% uplink and 54.43% downlink of the two-worker fixed profile. The one-flow native samples were concentrated on one forwarding worker. In the sixteen-flow duplex profile the corresponding stacks appeared on both worker threads. This attributes time to the local guest networking paths. It provides no evidence of a globally contended application mutex or of the same cost distribution on a physical NIC.

The normal unicast path only shares the immutable table and uses per-worker counters. Remaining serialization includes the control owner's PFCP update barrier, usage report aggregation and exceptional packet processing. Physical N3 can still have one outer-flow RX queue before software selection. Isolate NIC queue and softirq cost with an independent generator before deciding whether XDP or AF_XDP is warranted. [Reference uplink](performance/upf-v2-reference-ul.svg) · [Reference downlink](performance/upf-v2-reference-dl.svg) · [Fixed uplink](performance/upf-v2-fixed-ul.svg) · [Fixed downlink](performance/upf-v2-fixed-dl.svg)

## Reproduction and test scope

Use the same reference build and synthetic UE session for both runs, a matching 20 Gbps provisioned AMBR, 16/16 GTP batches and unchanged socket buffer defaults. Run the reference without worker configuration and rerun with fixed native steering and explicit worker pins. The harness records binary hashes, process and thread CPU times, configured CPU placement, N3 sockets, TUN descriptors, offered and received rates, and sequence errors. Its private namespaces prevent attachment to an operational network. [Worker matrices and commands](../../tests/performance/README.md)

- The unit and UPF unit suites passed. The compiler tests exercise live owner keys, a dual-stack default-rule shape, immutable replacement, conflicting filters and endpoints, and refusal of timing rules the workers cannot preserve.
- EPC attachment passed in 15.31 seconds. Stock 5G registration reproduced the known initial NGAP SCTP connection refusal. The readiness-gated compatibility regression passed IPv4, IPv6, IPv4v6 and the 20 Gb/s dual-stack case in 19.63 seconds. N4 decoding confirmed 20,000,000 Kbps in both QER fields. The native benchmark used a separate readiness-gated real session with normal NAS, NGAP and PFCP state.
- The full stock release suite finished with 16 passes and 9 failures. The failed entries were `eir-5g`, `eir-n5g`, `registration`, `vonr`, `slice`, `310014`, `handover-5gc`, `transfer` and `transfer-error`. All have failed in earlier WSL baseline runs. The `310014` entry reported an inherited thread teardown timeout and passed a separate retry in 7.42 seconds. The failures remain in the stock record. [Baseline failure history](BASELINE.md)
- The three-session multicast fixture passed with the native profile enabled in compatibility TUN-steering mode. It delivered 3,000/3,000 GTP-U copies to three recipients, 2,000/2,000 after one release, and 1,000/1,000 to the last session. IPv4 and IPv6 reached the LAN with preserved source addresses. The owner performs this replication.
- Four focused live forwarding smoke cases passed with ASan/UBSan on the new UPF translation units linked against the existing release dependencies. The native GTP and inner-IP parser functions, compiled verbatim in a separate Clang libFuzzer harness, completed 20,000 seeded cases without a sanitizer diagnostic. A minimal ThreadSanitizer program on this guest failed with an unexpected memory mapping. No ThreadSanitizer claim extends to the UPF.
- The private `dpkg-buildpackage -b -uc -us` build passed its seven packaging tests and produced 20 amd64 runtime packages at version `2.8.0+globex5gs2`. The extracted UPF package includes `globex5gs-upfd`, `globex5gs-perfcheck`, and the trusted-LAN service. The extracted UPF binary ran `-v` with the extracted libraries and contains the native backend startup marker. All runtime packages passed SHA-256 verification. Service startup was tested with the private Meson install. Native Debian service activation, upgrades, and reboot remain separate checks.

## 32-worker follow-up

The follow-up starts at `b5eb0f7f8` on `multithreaded-upf`. In private Ubuntu 22.04 WSL2 namespaces, the GCC 11.4.0 release build produced UPF ELF build ID `f3e0e71996c4a7b0714657abc39b17e75d63cfaf`. These are software correctness tests on 16 guest CPUs. The explicit 32-worker run shares those CPUs.

- With 128 source ports spaced 32 apart, the original hash selected one queue in each selector probe. The revised hash used 29–32 N3 queues across the tested IPv4 and IPv6 UDP and TCP cases, and all 32 N6 queues in the IPv4 and IPv6 UDP cases. Repeated packets from each flow stayed on the same queue.
- The held-session regression ran 512 duplex UDP flows with the same port stride using one PDU session and one outer tunnel. For each of the 64- and 1,400-byte cases, all 32 workers forwarded uplink and downlink traffic. Each direction delivered all 20,000 packets. Worker packet and byte counters agreed with the endpoints. The verifier observed zero loss, duplicates, invalid packets or reordering. [Reproduction commands](../../tests/performance/README.md#check-the-32-worker-limit)
- The running daemon opened 32 fixed TUN queues and 33 N3 sockets. Configuration rejected `workers: 33`. All 32 idle workers remained blocked in `poll` over a 750 ms sample with zero voluntary worker context switches. SIGTERM returned a successful exit in about 65 ms. Fixed-steering startup without `CAP_BPF` failed cleanly, and the next start reused the same lab TUN.
- A private PFCP test sent 16 packets per direction after each accepted modification. Both open gates delivered 16/16. Closing uplink delivered 0/16, closing downlink delivered 16/0, and reopening both restored 16/16. Setting the uplink FAR to DROP delivered 0/16, and restoring FORW restored 16/16. The reference delivered 16/16 after every modification. This tested packets sent after acknowledgment. Previously queued packets, handover and TEID reuse remain open.
- All seven Meson unit targets passed, including the new Update QER Gate Status case. Isolated EPC attachment and readiness-gated 5G registration passed with IPv4, IPv6 and IPv4v6 coverage. The two-worker fixed-steering order test delivered 620,938 packets on one downlink worker after uplink training with zero observed reordering and 11.29% loss under the higher offered load. With 32 native workers and kernel TUN steering, the three-session multicast fixture delivered all 3,000, 2,000 and 1,000 GTP-U copies as recipients were released. Multicast replication remains on the owner path.

## Main integration check

On 2026-12-07, the release executable from `6eaede5aa` passed all seven Meson unit targets, isolated EPC attach and readiness-gated 5G registration. A repeat of the 32-worker fixture delivered all 20,000 packets per direction in each packet-size case with zero observed reordering. The multicast run again delivered 3,000, 2,000 and 1,000 copies as sessions were released and preserved the UE's source address in both IP families. The staged install contained `globex5gs-upfd` and the socket-default configuration template. These checks used the isolated Linux lab. [Benchmark commands](BENCHMARKING.md#native-worker-validation) · [Install staging](INSTALLATION.md#stage-or-install-privately)

## Qualification gates

| Item | Status |
| --- | --- |
| Actual simultaneous forwarding from one PDU session | Verified in the isolated lab through per-worker counters and CPU time. |
| Steady single-flow ordering after reverse traffic | Verified for the fixed N6 regression and eligible traffic. |
| At least 1.6 times single-worker throughput with two workers | Verified in both directions for the 64-flow UDP case. Loss at that load was 17.39% uplink and 14.71% downlink. |
| At least 2.8 times single-worker throughput with four workers | Not achieved in this fixture. The measured ratios were 1.43 uplink and 1.60 downlink. The four-worker run received a lower offered rate, so an independent generator is required to establish the scaling ceiling. |
| Complete mobility, idle buffering, QoS, advanced URRs and packet rule parity on the native path | Open. Some traffic still uses the reference owner, and aggregate bitrate enforcement is absent. |
| Production startup and rollback | Private build and staged install verified. Dedicated Linux service activation and networking across reboot remain to be tested. |
| Sustained 6 Gbps in either direction for one PDU session, including the single-flow target | Not achieved in this fixture. The generator did not reach the requested rate. |
| Physical N3 receive and transmit queue scaling, 20 Gbps aggregate, 25 Gbps-class networking, and 10 Gbps one-session stretch | Unable to test with the available hardware. |
| Sustained 60-minute run and less than 0.01% UDP loss at 6 Gbps | Unable to test at acceptance load. Use independent traffic endpoints and record their measured capacity. |
| Sub-millisecond added forwarding latency and no unintended release | Partially verified. The 60-second session released normally. The reported latency includes both endpoints and WSL scheduling, and p99 exceeded 1 ms. |

Before promotion, qualify a dedicated queue-affine Linux deployment with controllable hardware RSS, independent traffic endpoints, and a long-running PFCP transition fixture. Preserve the socket reference for parity checks. Complete common flow admission, aggregate QoS enforcement, transition ordering and the remaining regression work before making the native engine the default. Keep logs and captures in the private WSL log directories.
