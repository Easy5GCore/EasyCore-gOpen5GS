# Phase 0.6 engineering and validation record

Development is on `feature/transparent-lan-multicast`, based on published EasyCore-gOpen5GS `main` at `7f36a522e9443b76f299ac90c1a0e34c5b640c2c`. Validation used Ubuntu 22.04.5 WSL2 on the native ext4 filesystem, GCC 11.4, Meson 0.61.2, Ninja 1.10.1, Python 3.10 and MongoDB 8.0.38. Logs and packet captures remain private under `~/globex5gs-phase06/logs`. The production core, LAN, gateways and RAN were outside the test topology.

## Review map

| Group | Files and responsibilities |
| --- | --- |
| Unicast and Linux link policy | `misc/trusted-lan/policy.py` validates the site and live interfaces. `firewall.py` adds scoped owner-chain rules. `relay.py` implements the VLAN/TUN packet link and per-direction counters. |
| UPF classification and replication | `src/upf/multicast.c` checks IP scope, ownership and PFCP selection. `gtp-path.c` invokes the existing send, accounting and buffering paths per recipient. `lib/pfcp/handler.c` records incomplete SDF policy for fail-closed multicast handling. |
| Discovery | `misc/trusted-lan/discovery.py` implements bound sockets, scope checks, mDNS/opaque UDP relay, bounded pending responses and loop suppression. |
| Installation | `configs/globex5gs/` provides the disabled site template and UPF sample. `configs/systemd/`, `misc/meson.build` and `debian/` integrate service, dependencies and packaging. |
| Testing and monitoring | `tests/unit/upf-multicast-test.c` and its UPF fixtures, `tests/trusted-lan/`, `tests/registration/multicast-lab.c` and its registration fixture, `src/upf/metrics.c`, and the Linux helper counters. |
| Documentation | `AGENTS.md` and project records with the [deployment guide](MULTICAST.md) and [Linux integration notes](TRUSTED-LAN-LINUX.md). |

## Observed results

| Validation | Result |
| --- | --- |
| Native debug build | Passed. Phase 0.5 baseline and the Phase 0.6 changes were built in the Phase 0.6 ext4 checkout. |
| Linux trusted unicast | nftables and iptables-nft each passed LAN- and UE-initiated TCP and UDP over both families, custom IP protocol 253, same-TUN UE traffic and address preservation with an existing MASQUERADE rule. Stop and cleanup restored the original firewall rules and restrictive forwarding. |
| Linux multicast | Both firewall backends passed both directions with arbitrary IPv4/IPv6 application group addresses, non-UDP protocol, one routing hop, no duplicate, and negative spoofing, exhausted-hop and control-group checks. A cooked socket test proved that cBPF excluded unicast from the relay input. |
| UPF unit and sanitizer | Focused tests covered protocol scope, hop adjustment, fragments, address ownership and DNN isolation, PDR/FAR precedence and QER state. The final GCC ASan/UBSan `upf-unit` test passed in 0.21 seconds. |
| Simulated 5G fan-out | Three simultaneously established dual-stack sessions passed LAN-to-UE, UE-to-LAN and UE-to-UE for IPv4 and IPv6. N3 and N6 captures preserved multicast destinations, source addresses and payloads. N3 assertions verified per-session TEIDs and QFI, no reflection to the sender, and two copies after the first session was released. IPv4 and IPv6 mDNS queries from the LAN also reached all three N3 sessions with inner hop value 255. |
| Scoped discovery | Seven Python unit tests plus a private TUN/veth integration test passed IPv4 and IPv6 mDNS enumeration, QU and legacy replies, announcements, TTL-zero goodbyes, loop suppression, hop and checksum checks, and configured opaque UDP discovery. An IPv6 SSDP M-SEARCH got a unicast reply with its original LOCATION. A discovered arbitrary DNS-SD service accepted application TCP connections over both families and saw the original UE-addressed source. The IPv6 test used a routable UE source. |
| Full stock Meson suite | **13 passed, 12 failed, 0 timed out**. Phase 0.5 stock was 10/13/2 and Phase 0 was 14/11/0. All eight unit/focused entries and EPC attach passed. Attach took 15.85 seconds. The stock 5G registration test again hit the initial SCTP connection refusal. `310014` reproduced its stock abort. |
| Targeted 5G registration | All three ordinary IP modes passed the AMF-readiness-gated registration diagnostic, including assigned addresses, standard DNS behavior and existing user-plane probes. |
| Targeted EPC retry | `310014` passed with line buffering and info-level logging. The full stock result remains recorded above. |
| Staged and private source install | Staging produced the daemon, disabled site YAML and relay modules. A private reinstall preserved an edited site YAML byte for byte. The installed disabled profile check passed, as did systemd validation of the generated relay and UPF units. Systemd reported warnings for unrelated WSL host units. |
| Debian build and upgrade | Built 21 `2.8.0+globex5gs2` packages and passed all seven package unit tests. A disposable Ubuntu 22.04 container upgraded all 21 from `+globex5gs1` using the normal conffile keep option. It preserved the custom UPF file, previous UPF enablement and an upstream Open5GS sentinel. The new site YAML defaulted to disabled and the helper did not start. Same-version reinstall preserved both edited conffiles. Removal and purge preserved the sentinel and live forwarding values. The WSL host forwarding values stayed at IPv4 `1` and IPv6 `0`. |

The stock failures were `eir-4g`, `eir-5g`, `eir-s13`, `eir-n5g`, `registration`, `vonr`, `slice`, `310014`, `handover-epc`, `handover-5gc`, `transfer` and `transfer-error`. See `debug-stock-suite.log`, `ip-mode-diagnostic.log` and `310014-diagnostic.log`. The stock run used the default disabled profile. Diagnostic runs were recorded separately.

The optimized package build and versioned upgrade logs are `~/globex5gs-phase06/package-build.log` and `package-upgrade.log`. The package build reported the inherited duplicate branch in `lib/ipfw/tables.c` and the bundled Prometheus SONAME warning. The upgrade used a container without a booted systemd instance.

Confirmed N3 and N6 packet capture example. The IPv4 group `239.214.23.19` and IPv6 group `ff15::17a` were absent from the site configuration. LAN multicast emitted one IPv4 or IPv6 datagram and each reached TEIDs 1, 2 and 3 with the inner group, UDP destination port 45971 and hop value 35. The two UE-originated probes kept their UE source addresses and each reached two other TEIDs and the LAN. After UE 1 released its PDU session, only TEIDs 2 and 3 received the later LAN probes. The test gNB inspected QFI 1 from the actual encapsulation.

## Local throughput and resource measurements

This is an offered-load microbenchmark on Linux TUN and veth interfaces. It measures application payload, including effects of Linux scheduling. No radio or N3 tunnel participates in these measurements.

| IPv4 UDP traffic, 1,200-byte payloads | Offered | Delivered | Delivered throughput | Relay CPU |
| --- | ---: | ---: | ---: | ---: |
| Unicast, helper stopped | 24,000 at 6,000 packets/s | 24,000 | 57.65 Mb/s | — |
| Unicast, helper active with cBPF | 24,000 at 6,000 packets/s | 24,000 | 57.65 Mb/s | Rounded to 0% |
| Multicast, TUN to LAN | 24,000 at 6,000 packets/s | 24,000 | 57.65 Mb/s | 90.26% of one CPU |
| Multicast, LAN to TUN | 24,000 at 6,000 packets/s | 24,000 | 57.65 Mb/s | 56.04% of one CPU |

The final relay used 16,616 KiB RSS. An A/B run with Linux's default packet socket queues dropped 1,077 packets on TUN ingress and 664 on LAN ingress for the same offered workload. The 1 MiB per-socket request yielded 2,097,152 bytes as reported by Linux and eliminated those drops in the repeated test. The final relay reported zero kernel receive or egress queue drops for that sample. The lower-rate 2,000 packets/s test also delivered all packets. These runs establish local performance at the tested offered rate. Backend workloads, concurrent senders and higher sustained fan-out can have different limits.

The simulated 5G benchmark sent three bursts of 1,000 IPv4 datagrams at approximately 1,000 packets/s with 1,200-byte payloads. Distinct recipient counts came from actual PDU session release. N6 recorded all 3,000 offered datagrams and N3 recorded all 6,000 expected copies. The sender and test gNB reported the following.

| Active sessions | N3 capture | Simulated gNB application received | Elapsed to last reception |
| ---: | ---: | ---: | ---: |
| 3 | 3,000/3,000 | 3,000/3,000 | 1.000 s |
| 2 | 2,000/2,000 | 2,000/2,000 | 1.000 s |
| 1 | 1,000/1,000 | 994/1,000 | 1.019 s |

The routed relay logged zero queue and egress drops. Packet captures logged zero capture drops. The six missing application reads in the last burst occurred after N3 capture. The exact cause at the simulated receiving socket was not separately instrumented. This is a local offered-load test, with about 9.6 Mb/s of inner payload offered per session. It does not establish saturation throughput or portable real-radio capacity. See `5g-multicast-final.log` and its N3/N6 capture directory.

## Remaining validation and deployment dependencies

- Use the authorized RAN lab to verify physical UE modem and OS behavior, recovery after mobility and handover, cross-gNB replication, and concurrent cellular applications. No Spotify Connect, AirPlay, AirPrint, Cast, Sonos, Matter, printer, scanner, Windows, SMB, industrial endpoint, or other consumer product interoperability is claimed.
- Verify that the site's switch and router deliver arbitrary multicast to the LAN-facing interface, advertise no conflicting routes, and route back to every UE prefix without translation. The multicast profile does not provision external equipment.
- Ordinary IP multicast flooding is supported without joins. Membership-aware delivery, multicast routing protocol participation, broadcast relay, fragmented multicast, and native 3GPP MBS are outside this implementation. A standalone mDNS proxy test confirms that routable advertised endpoints work. IPv6 UE discovery sourced only from a link-local address and advertised link-local-only services remain limitations.
- Multi-UPF mobility or fan-out, idle multicast paging through a physical RAN, hardware-based throughput, and boot-time activation in a rebooted systemd environment require separate validation. Maintain the exact UPF and site profile relationship and preserve old configuration during staged rollout.
