# EasyCore-gOpen5GS changelog

## Unreleased · Identifier rename · 2026-12-31

- Renamed the fork's technical names from `globex5gs` to `easycore`: the Meson project, the daemons (`easycore-<nf>d`), systemd units, packages, `/etc/easycore`, `/var/log/easycore`, the `easycore` database and account names, the `EASYCORE_*` environment variables, the `easycore_*` Prometheus metric names, the `easycore-dbctl` and `easycore-perfcheck` tools and the `ecgtun` interface. Worker threads are now named `ecg-fwd-N` and `ecg-relay-N`, and the shared library symbols use the `ecg_dp_` and `ECG_DP_` prefixes. Records below this entry keep the names that were current when they were written.
- Rename table, old to new: `globex5gs-<nf>d` to `easycore-<nf>d`, `configs/globex5gs/` to `configs/easycore/`, `globex5gs_*` metrics to `easycore_*`, `glbxtun` to `ecgtun`, `glbx-fwd-N` and `glbx-relay-N` to `ecg-fwd-N` and `ecg-relay-N`, `GLOBEX5GS_*` to `EASYCORE_*`. A host that ran the old names must stop and disable the old `globex5gs-*` units before it starts the new ones; EasyOpen5GS does this itself.

## Unreleased · S2b peers · 2026-12-28

- Added opt-in handling of several ePDG nodes in the SMF, under `smf.s2b`, off by default. With `replace_cross_peer`, a WLAN attach through another ePDG node, or through a restarted one, releases the old session only after the new session's Gx CCR-I. The old session gets its PFCP deletion, Gx CCR-T and S6b STR, with nothing sent on S2b. The PCRF keeps the P-CSCF's Rx sessions when the UE address stays the same. With `peer_restart_cleanup`, a new Restart Counter from an ePDG releases its earlier sessions. With `path_failure_hold`, the SMF sends Echo Requests to ePDG nodes and releases the sessions of a node that stays unreachable. [Guide](../_docs/guide/05-s2b-peer-handling.md)
- `ogs_gtp2_check_peer_restart()` now reports a peer restart to its caller.

## Unreleased · Native EPC user plane · 2026-12-18

- The native SGW-U now steers G-PDUs by TEID alone, so each bearer stays on one relay worker and leaves in arrival order, as on the socket backend. With the per-flow steering it shared with the UPF, one bearer's TCP connections left from several CPUs interleaved, and an LTE eNB delivered about half the downlink throughput. The UPF keeps per-flow steering. [Steering](EPC-NATIVE-USERPLANE.md#shared-dataplane-library)
- Added the opt-in Linux `native` SGW-U backend. Up to 32 relay workers forward established S1-U and S5/S8-U bearers, and the owner keeps idle buffering, indirect forwarding, End Markers and path management. The socket backend remains the default. [Design](EPC-NATIVE-USERPLANE.md)
- Admitted EPC default bearers into the native UPF in its PGW-U role, including bearers without an APN-AMBR QER.
- Moved the reuseport socket group, worker pool and rings shared by the UPF and SGW-U into `lib/dataplane` without changing UPF behaviour. The two daemons also share the `performance` parser, PFCP rule checks, table index, batch send loop and socket buffer setup there.
- A relayed End Marker is now held until every SGW-U worker has read past it. The owner no longer pauses all workers to relay their queued G-PDUs itself. The UPF and SGW-U wait for worker transmit queues before sending End Markers.
- The SGW-U closes GTP-U before PFCP at shutdown. A second process can no longer join an SGW-U or UPF reuseport group on the same GTP-U address.
- An SGW-U relay worker drops an empty datagram instead of handing it to the reference handler, which aborted on one read before the steering program was attached.
- The SMF's `/pdu-info` reports each session's `rat_type`, such as `NR`, `EUTRAN` or `WLAN`.
- Added an EPC mode to the performance fixture and SGW-U forwarding-table unit tests.
- The UPF and SGW-U share one `performance` parser. With `backend: socket`, both now ignore native-only settings with a warning instead of refusing to start, so switching backend needs only the `backend` line.

## Unreleased · Phase 0.8 · 2026-12-07

- Integrated the opt-in Linux `native` UPF backend with up to 32 workers, inner-flow N3 steering, and multiqueue IP TUN. The socket backend remains the default.
- Published PFCP forwarding state before acknowledging session changes and enforced directional QER gates and FAR discard actions in ordinary fallback forwarding.
- Verified all 32 workers forwarding in both directions through one simulated PDU session. Hardware throughput, queued-packet handover and TEID reuse remain open. [Lab results](UPF-V2-PERFORMANCE.md#32-worker-follow-up)
- Updated the installation, deployment, testing and architecture guides for both UPF backends.

## Unreleased · Phase 0.7 · 2026-12-01

- Added opt-in Linux GTP-U receive and transmit batching, per-socket buffer sizing, and UPF I/O counters. The compatibility profile retains individual GTP-U socket calls.
- Preserved high-bitrate values across subscriber provisioning and 5G signaling. Validated a configurable 20 Gb/s aggregate maximum bitrate in both directions on an isolated PDU session.
- Added the native single-session performance fixture, read-only host diagnostics, and the initial before-and-after performance report. Multi-gigabit target qualification remains open.

## Unreleased · Phase 0.6 · 2026-12-01

- Added opt-in scoped, no-NAT trusted LAN routing for IP PDU sessions with nftables or iptables integration.
- Added IPv4 and IPv6 multicast flood replication with per-session PFCP policy, tunnel/DNN isolation and Linux link forwarding.
- Added scoped mDNS and configurable discovery relaying, a systemd-managed Linux helper and reproducible isolated test fixtures.

## Unreleased · Phase 0.5 · 2026-11-28

- Renamed the Open5GS core daemons, the WebUI, packages, service names, templates, container files, and administrator commands. Namespaced installed libraries, freeDiameter files, database and logs for side-by-side installation.
- Changed the default UE IPv4 pool to `10.30.100.0/22`, with `10.30.100.1/22` on `glbxtun`, and UE DNS to `10.20.100.6` and `10.20.100.7` in that order.
- Added persistent native Linux forwarding setup, isolated installation and network validation, and a migration reference. IPv6 addressing and the distinction between forwarding and administrator-controlled NAT are preserved.

## Unreleased · Phase 0 · 2026-11-26

- Initialized the local origin/upstream configuration and development branches at the common Open5GS baseline `78f1b0af7d79049796158e0fe1ad8147b59f8a7a`.
- Established Ubuntu 22.04 WSL2 build directories and a private network test lab. Documented build and test observations, baseline reproduction, and remaining limitations.
- Added project instructions, the source and standards review, and a CI proposal. Added an isolated Meson test runner and an ignored local scratch path.
