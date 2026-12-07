# Phase 0.7 user-plane performance

This record covers the Phase 0.7 socket benchmarks. The frozen comparison baseline used commit `7f36a522e9443b76f299ac90c1a0e34c5b640c2c` plus the 47 pending files reviewed at the end of Phase 0.6. Its normalized source overlay SHA-256 is `d5b7801267cba2c0b5b8f1207429987caa7d9a2fa689acddb747d9db76de8641`. The baseline release UPF SHA-256 is `ef3bcca77f963ffa91e4146d83eff3ad36942e62d68381705342608bf9170ff7`. [Reproduce the test setup](BENCHMARKING.md) · [Phase 0.8 native UPF results](UPF-V2-PERFORMANCE.md)

## Environment and baseline

Ubuntu 22.04.5 WSL2, kernel `6.18.33.2-microsoft-standard-WSL2`, exposes 16 virtual CPUs on one reported NUMA node with a Xeon Gold 6222V model string. Release builds used GCC/G++ 11.4.0, Meson 0.61.2 and Ninja 1.10.1. The isolated fixture used MongoDB 8.0.38, loopback for N3, veth for N6, and one UPF event-loop CPU with independent generator and receiver pins. The guest synthetic NIC was outside the packet path. Hardware IRQ distribution, actual physical queue speed, thermal behavior and memory bandwidth were unavailable. An independent upstream forwarding benchmark was outside the comparison. [Hardware evidence](HARDWARE-RECOMMENDATIONS.md)

The baseline already used bounded readiness draining. An initial one-session release sweep at 1,400 bytes and 115,000 offered packets/s (approximately 1.29 Gb/s inner IP) delivered 794–809 Mb/s uplink and 853–898 Mb/s downlink across repeated runs. Uplink losses matched UDP receive buffer errors. Downlink losses matched TUN transmit-queue drops. At 64 inner bytes and 100,000 offered packets/s the initial sweep delivered 65,068 pps uplink and 73,039 pps downlink. The N3 UDP socket exposed 212,992 receive bytes and 212,992 transmit bytes. The comparative runs below use their own matching controls.

## Profiling findings

- The inherited release emits one `recvfrom` and one TUN write per N3 uplink packet. It emits one TUN read and one `sendto` per routed downlink packet. Separate strace runs observed about 2,085 receives and writes for 2,084 delivered uplink packets, and about 2,479 reads and 2,480 sends for 2,478 delivered downlink packets. Tracing changed the achieved rate.
- CPU-clock profiling sampled 165 uplink and 152 downlink stacks with no reported sample loss. The largest sampled kernel symbol was `_raw_spin_unlock_irqrestore` at 58.2% uplink and 66.4% downlink. Stacks show local delivery wakeups beneath the TUN write and GTP UDP send. This measures this guest's kernel delivery path. It does not establish hardware lock contention or the same profile on physical N3 and N6 links. [Uplink flame graph](performance/baseline-ul.svg) · [Downlink flame graph](performance/baseline-dl.svg)
- A repeat with batch 16/16 on the final binary collected 131 uplink and 124 downlink samples with no sample loss. Inclusive stacks passed through TUN write in 77.1% of uplink samples and `sendmmsg` in 81.5% of downlink samples. At the 8,000 pps profiling load one receive call handled 12.35 datagrams on average, and one batched transmit call handled 13.30. The kernel I/O paths still accounted for most sampled CPU time.
- The largest evidenced loss sources were the UDP and TUN receive-side queues. The code still serializes PDR resolution, address ownership checks, buffer ownership and URR updates. The measurements do not isolate a PDR cache or allocation as the primary limiter, so this phase retains the normal rule lookup and ownership model. [Source and ownership review](USER-PLANE-ARCHITECTURE.md)
- Private Jammy packages provided perf 5.15.224, iperf3 3.9, sysstat 12.5.2, numactl 2.0.14 and bpftrace 0.14. Hardware PMU events for cycles and instructions were reported unsupported. No estimated IPC, hardware cache-miss rate or memory-bandwidth figure is reported. Raw artifacts remain under the private WSL work areas.

Direct veth endpoint calibration outside the core delivered 17.431 Gb/s in one two-second TCP run and 2.188 Gb/s in a four-stream run. Direct UDP delivered about 1.00–1.57 Gb/s application goodput across requested loads of 1–10 Gb/s. Those short calibration runs exposed generator and guest limits and substantial variation. They are not measurements of the UPF or evidence that test endpoints can qualify sustained 6 Gb/s UDP.

## Implementation

Linux can batch GTP-U receive and send using `recvmmsg` and `sendmmsg`. The default remains a batch size of one. The opt-in runtime settings include an explicit socket backend and receive and transmit buffer requests. The UPF continues using the same PFCP decisions and GTP headers. Transmit queues are local to one event-loop callback and cannot hold mutable session pointers into the next PFCP event. Six aggregate I/O counters report calls, datagrams and local drops. [Architecture](USER-PLANE-ARCHITECTURE.md) · [Configuration and MTU](KERNEL-TUNING.md)

The bitrate work corrects numeric range and encoding handling and adds a configurable experimental 20 Gb/s profile. Live decoding confirmed 20 Gb/s in both directions in NAS Session-AMBR, NGAP UE-AMBR and Session-AMBR, and the N4 QER MBR. This verifies provisioning and signaling. The inherited socket UPF stores the QER values and has no per-QER bitrate shaper. [Bitrate provisioning and wire limits](BITRATES.md)

The read-only `globex5gs-perfcheck` command reports CPU and NUMA topology, NIC queues and offloads, RSS, per-process affinity and sockets, TUN queues, drops, and MTU checks. Use the hardware guide before changing any driver, host tuning or hypervisor setting. [Hardware guide](HARDWARE-RECOMMENDATIONS.md) · [Accelerated backend choices](ACCELERATION.md)

## Measured before and after

These are three-second offered-load comparisons at 1,400 inner bytes and 115,000 offered packets/s in each tested direction. Every row uses one active IPv4 PDU session and one inner UDP flow. Ranges show the two observed repeats. The candidate UPF binary used for this comparison had SHA-256 `97cca51bf1405363ae4e8e2810d1b1ae7082270aaf3b1ebdd9c97d5cea522e1c`. The final code review subsequently tightened control-packet ordering and fixed-pool cleanup. [Recorded measurements](performance/phase07-results.csv)

| UPF profile | Uplink inner Mb/s | Uplink loss | Downlink inner Mb/s | Downlink loss |
| --- | ---: | ---: | ---: | ---: |
| Phase 0.6 baseline | 621–827 | 35.76–51.75% | 902–945 | 26.64–29.83% |
| Phase 0.7 socket compatibility 1/1 | 816–856 | 33.55–36.68% | 646–890 | 30.90–49.83% |
| Phase 0.7 batch 16/16, default socket capacity | 832–846 | 34.31–35.40% | 873–877 | 31.90–32.21% |
| Phase 0.7 batch 16/16, 1 MiB requested per direction | 877–993 | 22.73–31.91% | 796–855 | 33.10–38.20% |

High-load batched uplink accepted about 15 datagrams per receive call versus about one in compatibility mode. The batched downlink sent about 16 datagrams per send call. UPF CPU time still approached a full assigned guest core in the high-rate cases. The syscall saving did not establish a consistent downlink throughput gain. The socket profile remains opt-in, with receive and transmit batching independently configurable. Tuned uplink increased delivered throughput in these runs and also raised high-load uplink latency. [Socket settings](KERNEL-TUNING.md)

At 65,000 offered packets/s per direction, the baseline duplex case delivered 305.49 + 321.56 Mb/s and the tuned candidate delivered 232.11 + 459.55 Mb/s of inner traffic. At 85,000 offered packets/s with 16 inner flows within the same session, the baseline delivered 665.22 Mb/s uplink and 693.65 downlink. The tuned candidate delivered 768.95 and 723.77. These are separate cases. They do not demonstrate multicore or multi-session scaling.

### TCP application goodput

Iperf3 used a native UE TUN adapter connected to the same provisioned N3 session and a separately pinned LAN endpoint. The adapter adds measurable processing. These three-second runs preserve the UE source IP and report received application Mbps.

| TCP streams in one session | Phase 0.6 uplink | Tuned Phase 0.7 uplink | Phase 0.6 downlink | Tuned Phase 0.7 downlink |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 417.48 | 577.56 | 510.57 | 587.34 |
| 4 | 418.69 | 546.16 | 713.20 | 576.88 |

TCP retransmits and adapter CPU are recorded separately. The adapter reported no send or TUN write failures in those runs. Differences vary by direction and flow count.

### High offered rates and queue sensitivity

The target matrix requested 1, 2, 4, 5, 6, 8 and 10 Gb/s of inner IP traffic per run. Two-second sender rates topped out at 3.293 Gb/s uplink and 2.813 Gb/s downlink. The highest delivered runs were 1.083 Gb/s uplink and 0.995 Gb/s downlink, with 45.72% and 61.74% loss, respectively. These rates are short lossy peaks. At the requested 6 Gb/s case the sender actually sent 2.785 Gb/s uplink and 2.639 Gb/s downlink, with 69.58% and 64.65% loss. The fixture did not supply an actual 6 Gb/s load.

In separate candidate downlink repeats, increasing the disposable TUN's transmit queue from 500 to 2,000 eliminated 182 drops in the lower-rate case. Under the 115,000 pps case, downlink throughput ranged from 908–939 Mb/s at 500 entries and 773–870 Mb/s at 2,000. Sampled p99 rose from 16.7–18.3 ms to 48.8–57.6 ms. The larger queue failed to help the high-load cases in the lab and is not a deployment default.

### Sixty-second duplex and latency

The single-session soak offered 12,000 packets/s per direction at 1,400 bytes. The session stayed established for the run and released normally afterward. Uplink delivered 127.13 Mb/s with 5.41% loss and downlink delivered 130.42 Mb/s with 2.96%. There were no observed duplicates or within-flow reordering in this run. The UPF used 30.99 CPU seconds and its reported RSS and high-water mark were both 35,656 KiB at the end. The experiment does not prove leak-free 60-minute operation.

| Sampled one-way path | Median | p95 | p99 | Maximum sampled |
| --- | ---: | ---: | ---: | ---: |
| Soak uplink | 0.677 ms | 10.56 ms | 44.35 ms | 1,314.55 ms |
| Soak downlink | 0.602 ms | 4.91 ms | 14.40 ms | 1,306.69 ms |

The kernel logged 38,947 UDP receive-buffer errors and 21,304 TUN transmit drops during that case. Samples include the two test endpoints, the shared WSL scheduler and both socket queues. They are not a pure UPF latency figure. [Timing and topology](BENCHMARKING.md)

## Build and regression validation

| Validation | Observed result |
| --- | --- |
| Integrated release build | Meson/Ninja built the final UPF with GCC 11.4.0. Its SHA-256 was `20f1d4aa0d454a4842660d23ecc0cb5baef2c75ddea229a33edf7c551d82b954`. |
| Stock release suite | 14 passed, 11 failed, zero timed out, with 168.75 seconds of reported test execution. All eight unit and focused tests passed. EPC attach passed in 20.33 seconds, and `310014` passed in 8.64 seconds. |
| Readiness-gated 5G SA diagnostic | IPv4v6, IPv4-only, IPv6-only and the 20 Gb/s dual-stack registration case passed in 31.11 seconds in the separate debug build. |
| Final batch 16/16 smoke test | Delivered all 10,016 packets in each direction in the separate uplink, downlink and duplex runs, with no duplicates or reordering. The lightweight two-second cases delivered 48.08 Mb/s per active direction. |
| AddressSanitizer and UndefinedBehaviorSanitizer | The focused UPF tests passed. A live one-session debug run with the instrumented UPF also completed the uplink, downlink and duplex smoke cases without a sanitizer diagnostic. That run omitted the harness's `stdbuf` preload. |
| GTP-U header fuzzing | The inherited seeded libFuzzer target completed 10,000 inputs with no ASan or UBSan diagnostic. This focused Clang build instrumented the parser translation unit and harness and linked the supporting release libraries. |
| Batched multicast | The IPv4/IPv6 forwarding fixture passed. At 1,000 IPv4 inputs per phase the final build delivered 3,000/3,000 GTP-U copies to three sessions, 2,000/2,000 after one release and 999/1,000 to the last session. The one-session sender took 1.877 seconds for the burst. The N3 capture confirmed the original IPv4 and IPv6 multicast groups and the intended recipient TEIDs. This test exercises replication and session release at a low packet rate. |
| Trusted LAN and service discovery | Separate nftables and iptables namespace fixtures passed, including original source-address verification for bidirectional dual-stack TCP and UDP. Discovery tests exercised mDNS queries, unicast replies, service announcements and withdrawal, IPv6 SSDP, and actual TCP connections to an arbitrary DNS-SD service in both families. |
| Staged install | Meson `DESTDIR` install staged the annotated UPF YAML and `globex5gs-perfcheck`. The installed utility had mode `0755` and ran its help command. |

The stock failures were `eir-4g`, `eir-5g`, `eir-s13`, `eir-n5g`, `registration`, `vonr`, `slice`, `handover-epc`, `handover-5gc`, `transfer` and `transfer-error`. All were also in the Phase 0.6 failure set. Stock registration hit the initial SCTP connection refusal at `127.0.0.5:38412`. Handover and sustained concurrent PFCP updates remain unqualified. The ThreadSanitizer runtime aborted a minimal thread probe with an unexpected memory mapping on this guest, so no TSan result is available for the UPF. The raw suite log, generated Meson logs, and captures are private under `~/globex5gs-phase07/logs`. [Phase 0.6 regression observations](PHASE-0.6.md)

## Acceptance status

| Target | Status | Evidence or dependency |
| --- | --- | --- |
| Sustained 6 Gb/s single-session downlink | Not achieved | Highest local downlink was 0.995 Gb/s in a short lossy run. |
| Sustained 6 Gb/s single-session uplink | Not achieved | Highest local uplink was 1.083 Gb/s in a short lossy run. |
| 10 Gb/s single-session stretch | Unable to test with available hardware | The 10 Gb/s requested rows sent far less than 10 Gb/s. |
| At least 20 Gb/s aggregate and 25 Gb/s-class scaling | Unable to test with available hardware | No qualifying physical NIC, generator, or separate aggregate lab. |
| Less than 0.01% UDP loss at 6 Gb/s | Unable to test with available hardware | The generator and guest did not reach 6 Gb/s. Loss exceeded the objective at substantially lower rates. |
| At least 60 minutes at sustained 6 Gb/s | Unable to test with available hardware | A 60-second single-session duplex run was completed at a lower load. |
| Sub-millisecond added forwarding latency | Partially verified | The local soak median was sub-millisecond. Its tail latency exceeded the target, and pure UPF latency was not isolated. |
| Session stability during high load | Partially verified | A real session held and released in the tested cases. Prolonged target-rate load, mobility and concurrent state changes require hardware qualification. |

These measurements used the portable compiler configuration. Phase 0.8 added multiqueue forwarding, inner-flow steering and configurable workers for eligible traffic. Hardware offload, jumbo inner packets, LTO, PGO and site host tuning still need measurements on the intended hardware. [Native UPF validation and open gates](UPF-V2-PERFORMANCE.md#qualification-gates) · [Acceleration and topology requirements](ACCELERATION.md)
