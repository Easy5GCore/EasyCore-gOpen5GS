# EasyCore-gOpen5GS

> **EasyCore-gOpen5GS** is the packet core source of the [Easy5GCore](https://github.com/Easy5GCore) stack: a fork of
> Open5GS with the fixes and features the stack needs. It is not installed by hand:
> [EasyOpen5GS](https://github.com/Easy5GCore/EasyOpen5GS) builds it on each core host from the commit pinned in its
> `packaging/open5gs/source.env`, and an upgrade is a pin bump there. Fixes for the stack land on `main` here. How the
> whole stack is deployed: EasyManager's
> [deployment workflows](https://github.com/Easy5GCore/EasyManager/blob/main/docs/guides/deployment-workflows.md).

EasyCore-gOpen5GS is an independent fork of [Open5GS](https://github.com/open5gs/open5gs) for private enterprise LTE and 5G SA networks.

- [Installation, defaults and migration](docs/easycore/INSTALLATION.md)
- [Native multithreaded UPF lab setup](docs/easycore/UPF-V2-DEPLOYMENT.md)
- [Development and validation](docs/easycore/DEVELOPMENT.md)
- [Project documentation](docs/easycore/PROJECT.md)
- [Patches, fixes and features](#patches-fixes-and-features)

EasyCore-gOpen5GS supports routed IP PDU sessions with optional trusted LAN access and multicast. The default UPF uses the socket backend. On Linux, `backend: native` enables an experimental IP datapath with up to 32 forwarding workers, and the SGW-U has a native relay backend for LTE. The lab verified 32-worker forwarding through one PDU session. Hardware throughput and handover with queued packets still require qualification. Ethernet PDU sessions remain a future project objective. [User-plane architecture](docs/easycore/USER-PLANE-ARCHITECTURE.md) · [Validation results](docs/easycore/UPF-V2-PERFORMANCE.md)

## Patches, fixes and features

Everything Easy5GCore has added since the fork point is listed, with the commit and the reason, in
[docs/EASYCORE-CHANGES.md](docs/EASYCORE-CHANGES.md). In short:

| Area | Entries | Highlights |
| --- | ---: | --- |
| SMF | 10 | Wi-Fi (S2b) and LTE handover fixes, several ePDG nodes, QoS flow rollback, RAT type in `/pdu-info` |
| PCRF | 2 | Rx sessions and Framed-IP binding survive an access change |
| MME and AMF | 6 | Paging and TAI lists with several PLMNs, GUTI PLMN, combined attach without SGs |
| GTP-C | 2 | Node Restart Counter (TS 23.007) |
| UPF and SGW-U | 7 | N3 metrics, native workers for LTE default bearers, native SGW-U relay |
| Native data plane library | 8 | Shared code, End Marker ordering, send backpressure |
| Metrics | 8 | Optional Prometheus server in eight more network functions |
| Tests and documentation | 7 | LTE performance fixture, guides |
| Coming (feature branch) | 7 | S2a trusted WLAN in the SMF, SWx EAP-AKA' in the HSS |

## Upstream and licensing

EasyCore-gOpen5GS is a fork of [Globex5GS](https://github.com/GLOBEXIndustries/Globex5GS), which is itself based on [Open5GS](https://github.com/open5gs/open5gs), customised for the Easy5GCore stack. It incorporates work by Sukchan Lee and the Open5GS contributors and by the Globex5GS authors. The inherited source notices, [license](LICENSE), and [third-party attribution](debian/copyright) describe the applicable terms. The core is AGPL-3.0-or-later, as upstream. Review the [licensing notes](docs/easycore/PROJECT.md#licensing-and-distribution) before distribution.

The [upstream documentation](https://open5gs.org/open5gs/docs/), [community discussions](https://github.com/open5gs/open5gs/discussions), and [contributor agreement](https://open5gs.org/open5gs/cla/) apply to the original project. The original developers also describe [upstream sponsorship](https://open5gs.org/#sponsors) and [commercial support for Open5GS](https://open5gs.org/open5gs/support/).
