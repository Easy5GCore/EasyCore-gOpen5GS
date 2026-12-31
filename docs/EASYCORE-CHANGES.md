# EasyCore-gOpen5GS: patches, fixes and features

This is the complete list of what Easy5GCore has added to this fork. EasyCore-gOpen5GS is a fork of
[Globex5GS](https://github.com/GLOBEXIndustries/Globex5GS), which is based on [Open5GS](https://github.com/open5gs/open5gs) 2.8.
The fork point is Globex5GS commit `7c41cfea9` (2026-12-07). Every commit on `main` after it is listed below, grouped by
area, with the short commit hash. Pure merge commits are left out, and there have been no upstream syncs since the fork
point. Work that is still on a feature branch is listed at the end.

Every change is off or neutral by default unless its entry says otherwise, so a node that does not set the new options
behaves as before. The packet core is built and deployed by [EasyOpen5GS](https://github.com/Easy5GCore/EasyOpen5GS) from
a pinned commit of `main`.

## Summary

| Area | Entries | What it covers |
| --- | ---: | --- |
| [SMF](#smf) | 11 | Wi-Fi (S2b) and trusted WLAN (S2a) access, LTE handovers, several ePDG nodes, QoS flow rollback, RAT type reporting |
| [HSS](#hss) | 1 | SWx EAP-AKA' for trusted WLAN access |
| [PCRF](#pcrf) | 2 | Keeping the IMS Rx sessions and the Framed-IP binding across an access change |
| [MME and AMF](#mme-and-amf) | 6 | Paging and TAI lists with several PLMNs, GUTI PLMN, combined attach without SGs, Handover Indication |
| [GTP-C](#gtp-c) | 2 | Node Restart Counter (TS 23.007) |
| [UPF](#upf) | 2 | N3 metrics, native workers for LTE default bearers |
| [SGW-U](#sgw-u) | 5 | Native relay workers for LTE user data and their ordering and shutdown rules |
| [Shared native data plane library](#shared-native-data-plane-library) | 8 | Code shared by the UPF and SGW-U native backends, End Marker ordering, send backpressure |
| [Metrics](#metrics) | 8 | An optional Prometheus metrics server in eight more network functions |
| [Tests](#tests) | 5 | LTE mode and named settings for the performance fixture |
| [Documentation](#documentation) | 7 | Guides for the above, stack placement, this list |

50 entries are on `main`. The 7 Hotspot 2.0 entries (S2a in the SMF, SWx EAP-AKA' in the HSS, their tests and docs) are on the `feat/hotspot20-easycore` branch until it is merged.

## SMF

| Commit | Change and reason |
| --- | --- |
| `6cba10298` | Lets the last E-UTRAN PDN connection of a UE move to WLAN. The SMF used to refuse with GTPv2 cause 126, so a phone that attached with the IMS APN alone could never move IMS to Wi-Fi. It now logs a warning and allows the handover. |
| `9d5153043` | Keeps the UE address on a WLAN to E-UTRAN handover (TS 23.402). The new session took the MME's static address instead of the WLAN session's, the phone saw a new address and dropped the PDN. The two sessions now swap address objects so the E-UTRAN session keeps the pool slot. |
| `a7e826da3` | Releases the session when a default bearer's Delete Bearer Response lacks the Linked EPS Bearer ID. Some ePDGs answer with a Bearer Context instead, which left the WLAN session behind after a handover (the UPF refused the partial removal). |
| `fc6682f20` | Skips a Modify Bearer Request bearer that belongs to another PDN connection of the UE, with a warning, instead of stopping at the first unknown bearer and leaving this session's own bearers unupdated. |
| `62952cd67` | Reports each session's RAT type (`rat_type`, for example `NR`, `EUTRAN`, `WLAN`) in `/pdu-info`, so a monitor can tell a Wi-Fi calling session from an LTE one. The field is absent when unknown, so older readers are unaffected. |
| `03677574f` | Handles `PDUSessionResourceFailedToModifyListModRes` (TS 38.413 8.2.3) in the AMF and SMF. A gNB that refuses a QoS flow now gets an answer instead of an error indication, and the SMF removes the flows the pending modification added. |
| `94a9eca79` | Builds the QoS flow rollback list from the session's live flows. A stale list could point at freed flows when the NG-RAN refused the release of a flow it never set up. |
| `0b9a607e4` | Keeps the QoS flows when the NG-RAN triggers IMS voice EPS fallback (TS 23.502 4.13.6.1), so the voice bearer follows the UE to LTE. Refusals for any other cause still roll back. |
| `d04424c89` | Adds opt-in handling of several ePDG nodes under `smf.s2b`: replace a session across nodes only after the new session's Gx CCR-I succeeded, release a peer's sessions when its Restart Counter changes, and send Echo Requests to ePDGs and release the sessions of a node that stays unreachable. Without it the old session was dropped with no PFCP deletion, Gx CCR-T or S6b STR, which leaked sessions at the UPF, PCRF and AAA. [Guide](_docs/guide/05-s2b-peer-handling.md) |
| `02968cfec` | `ogs_gtp2_check_peer_restart()` now tells its caller that a peer restarted. The library still releases nothing itself. The SMF uses it for the S2b peer handling above. |
| `f7ecbb6f0` | GTP-based S2a (trusted WLAN, TWAN) next to S2b, so a trusted WLAN gateway can set up sessions in the SMF. Branch `feat/hotspot20-easycore` only, until merged. [Guide](_docs/guide/06-s2a-trusted-wlan.md) |

## HSS

On the `feat/hotspot20-easycore` branch until merged.

| Commit | Change and reason |
| --- | --- |
| `fe762a065` | SWx Multimedia-Auth-Request with EAP-AKA', for authentication of trusted WLAN access. |

## PCRF

| Commit | Change and reason |
| --- | --- |
| `c3315f995` | Removes a Framed-IP binding only when the ending Gx session owns it. After a WLAN to E-UTRAN handover both Gx sessions share the UE address, and the old session's CCR-T deleted the new session's binding, so every Rx request failed and calls got no dedicated bearer. |
| `bb040a4d2` | Keeps Rx sessions when the UE address moves to another Gx session. Ending the old Gx session used to abort the P-CSCF's Rx session and the phone lost its IMS registration after an LTE to Wi-Fi move. A late Rx termination for a session the Gx session no longer holds is now answered instead of asserting. |

## MME and AMF

| Commit | Change and reason |
| --- | --- |
| `fa5433a07` | MME: sends the Handover Indication only in the handover's own Modify Bearer Request. It used to repeat on every later request of the UE, which made the SGW-C forward the bearers of all PDN connections and could tear down a new Wi-Fi session. |
| `b145e63c2` | MME: pages every eNB in the UE's registered TAI list (TS 23.401 5.3.4.3), each at most once, and fills the S1AP Paging TAI list from it. Before, only eNBs whose supported TA list matched the UE's current TAI were paged. |
| `3b53a1d54` | MME and AMF: also page the UE's last serving eNB or gNB while its S1 or NG association is up, and the AMF pages the whole registration area (at most 16 TAIs). A RAN node can broadcast a PLMN it did not announce in setup, and calls to idle phones failed. |
| `be69e4abc` | MME and AMF: put the serving PLMN in the GUTI and 5G-GUTI, and find UEs by S-TMSI on any served PLMN. With several PLMNs in one GUMMEI or GUAMI list the UE used to get a GUTI of the first PLMN, which broke re-authentication and made UEs unknown by S-TMSI. |
| `80d83c3f5` | MME and AMF: send only the serving PLMN's TAIs in the TAI list. A UE only accepts TAIs of its registered or an equivalent PLMN, and no equivalent PLMN list is sent, so the other PLMNs' TAIs were useless and confusing. Single-PLMN cores are unchanged. |
| `abecc3036` | MME: new option `combined_attach_without_sgsap: eps_only`. With no SGs peer for the UE's TAI, a combined attach or TAU is answered as EPS only with EMM cause 18 (CS domain not available), so UEs stop trying CS fallback that cannot work. Default unchanged. |

## GTP-C

| Commit | Change and reason |
| --- | --- |
| `362e8b165` | Implements the node Restart Counter (TS 23.007) for the MME, SGW-C and SMF. It is persisted per node, incremented at every start, sent in Echo and Create Session messages, and peer changes are logged. Before, Echo Responses copied the requester's value, so a restarted or failed-over core was invisible to its peers. Option `gtpc.restart_counter`, default on. |
| `b4de26b87` | Hardens the above: the peer counter is only learned from Echo Requests and Create Session messages, the state file is synced with its directory and strictly parsed, and the receive side logs only (no session release). The state file format is documented. |

## UPF

| Commit | Change and reason |
| --- | --- |
| `2c5579575` | Counts the N3 packet and volume metrics again, for the native backend too. They were compiled out upstream (per-packet metric updates slowed the data plane) and always read 0. Packet paths now add to plain counters that are published once a second. |
| `dbd437adc` | Forwards EPC default bearers on native workers. The native compiler rejected every EPS bearer the SMF installs (QFI 0, no QER without APN-AMBR, an uplink UE address IE), so LTE traffic through the UPF as PGW-U always took the slow owner path. |

## SGW-U

| Commit | Change and reason |
| --- | --- |
| `6589d27e7` | Adds the opt-in Linux `native` SGW-U backend: up to 32 relay worker threads forward established S1-U and S5/S8-U bearers, while the owner keeps idle buffering, indirect forwarding, End Markers and path management. The single event-loop thread was the LTE user plane's bottleneck. The socket backend stays the default. [Design](easycore/EPC-NATIVE-USERPLANE.md) |
| `edac4cd42` | A relay worker drops an empty datagram instead of passing it to the handler, which asserted and aborted the SGW-U when one arrived between socket bind and steering attach. |
| `0888057be` | Closes GTP-U before PFCP at shutdown. A Session Report sent for an idle bearer after the PFCP socket was freed crashed the stop. |
| `694d1248f` | Holds relayed End Markers while workers keep forwarding, and sends each one once every worker has passed it. The old flush paused every worker per marker, stalled PFCP and could still overtake queued packets. A marker held over 20 ms is sent with a warning. |
| `a7a9b077d` | Steers G-PDUs by TEID only, so each bearer stays on one relay worker and leaves in arrival order. Per-flow steering sent one bearer's TCP connections out of several CPUs interleaved, and an eNB delivered about half the downlink throughput. The UPF keeps per-flow steering. |

## Shared native data plane library

The UPF and SGW-U native backends share `lib/dataplane`.

| Commit | Change and reason |
| --- | --- |
| `b329bd336` | Moves the reuseport GTP-U socket group, worker pool and rings out of the UPF into a shared static library for the SGW-U relay. No behaviour change for the UPF. |
| `be954ce3e` | Refuses a GTP-U address another socket already holds. Two daemons given the same address (a native SGW-U and UPF on one host) both started, and traffic reached the wrong one. |
| `f991a10bc` | Review cleanups with no behaviour change: clearer names for the steering builder, ring and pool API, and an assert for the TEID selection invariant. |
| `44404b313` | Lets worker G-PDUs leave before an End Marker. Before the first End Marker of a modification the UPF and SGW-U wait, at most 10 ms, until worker socket send queues are empty, so the marker cannot reach the old base station first (TS 29.281 7.3.2). |
| `ef43f422a` | Shares the `performance` settings parser and lets the socket backend ignore native-only keys with one warning. Switching a UPF or SGW-U between backends now needs only the `backend` line. |
| `aa689769e` | Shares the TEID and address index, the PFCP rule checks and the batch send loop, which each daemon carried as its own copy. |
| `bbd6d62c7` | Shares the kick drain, asserts the UPF barrier like the SGW-U's, and splits the SGW-U state test into seven independent tests. |
| `0377e7953` | Waits out a full send buffer instead of dropping the rest of a batch. A virtio NIC's transmit ring full for under a millisecond lost the tail of a batch. The wait is bounded by `transmit_wait_us` (default 2000 us, 0 for the old behaviour) and the workers count their transmit calls and drops. |

## Metrics

Each of these adds an optional Prometheus metrics server, off unless the network function's config has a `metrics`
block, with NF-specific counters and gauges on the same library the PCF already used. The goal is metrics from every
network function.

| Commit | Network function |
| --- | --- |
| `f72bee18b` | SGW-C |
| `f48d908b7` | NRF |
| `7aad9a855` | SCP |
| `544dd489a` | AUSF |
| `6a4260a8a` | UDM |
| `767777ead` | UDR |
| `4fc67e3e9` | NSSF |
| `ceb45e39b` | BSF |

The SGW-U also gained an optional metrics server with per-worker relay counters in `0377e7953` (above).

## Tests

| Commit | Change and reason |
| --- | --- |
| `3f927202a` | Adds an EPC mode to the N3 performance fixture, so a 4G measurement includes the SGW-U hop (eNB to SGW-U to UPF as PGW-U). |
| `798925cc3` | The benchmark scripts take settings by name instead of 23 positional arguments, and TCP cases also sample the SGW-U's CPU and threads. The command line users run is unchanged. |
| `abec1663f` | S2a unit tests and a `non3gpp-s2a` functional test driven with a trusted WLAN gateway's frames. Branch `feat/hotspot20-easycore` only, until merged. |
| `9126dc11f` | S2a bearer requests the gateway never answers. Branch `feat/hotspot20-easycore` only, until merged. |
| `278e943f5` | EAP-AKA' key derivation vectors and an SWx request for each authentication scheme. Branch `feat/hotspot20-easycore` only, until merged. |

Most functional commits above carry their own unit tests (paging, GUTI, combined attach, Restart Counter, S2b peer
handling, SGW-U state, steering and End Marker order, native bearer compilation).

## Documentation

| Commit | Change and reason |
| --- | --- |
| `de388e6b2` | Describes the native EPC user plane and its validation. [Guide](easycore/EPC-NATIVE-USERPLANE.md) |
| `18cb6f0e1` | Documents the End Marker hold, the shared helpers and the new benchmark results. |
| `ee64bd60b` | Notes the empty-datagram drop and the `/pdu-info` RAT type. |
| `3766cdc4f` | Documents transmit backpressure, `transmit_wait_us` and the worker transmit counters. |
| `24894b4a9` | Places the fork in the Easy5GCore stack in the README. |
| `d9285841a` | The S2a trusted WLAN guide and changelog. Branch `feat/hotspot20-easycore` only, until merged. |
| `ef0f8e62d` | EAP-AKA' on SWx in the S2a guide and the changelog. Branch `feat/hotspot20-easycore` only, until merged. |

## Inherited from Globex5GS

These came with the fork point and are not Easy5GCore changes: the Globex5GS package, service and library naming, the
default UE network and DNS, persistent forwarding setup, trusted LAN and multicast routing, the native UPF backend with up
to 32 workers, high bitrate preservation, and the 5G-EIR. See the [changelog](easycore/CHANGELOG.md) for the records and the
[project documentation](easycore/PROJECT.md).
