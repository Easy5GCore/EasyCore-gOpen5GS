# Globex5GS

> **EasyCore-gOpen5GS** is the packet core source of the [Easy5GCore](https://github.com/Easy5GCore) stack: a fork of
> Globex5GS (itself a fork of Open5GS) with the fixes the stack needs. It is not installed by hand:
> [EasyOpen5GS](https://github.com/Easy5GCore/EasyOpen5GS) builds it on each core host from the commit pinned in its
> `packaging/open5gs/source.env`, and an upgrade is a pin bump there. Fixes for the stack land on `main` here. How the
> whole stack is deployed: EasyManager's
> [deployment workflows](https://github.com/Easy5GCore/EasyManager/blob/main/docs/guides/deployment-workflows.md). The
> rest of this README is upstream's.

Globex5GS is Globex Industries' independent fork of [Open5GS](https://github.com/open5gs/open5gs) for private enterprise LTE and 5G SA networks.

- [Installation, defaults and migration](docs/globex5gs/INSTALLATION.md)
- [Native multithreaded UPF lab setup](docs/globex5gs/UPF-V2-DEPLOYMENT.md)
- [Development and validation](docs/globex5gs/DEVELOPMENT.md)
- [Project documentation](docs/globex5gs/PROJECT.md)

Globex5GS supports routed IP PDU sessions with optional trusted LAN access and multicast. The default UPF uses the socket backend. On Linux, `backend: native` enables an experimental IP datapath with up to 32 forwarding workers. The lab verified 32-worker forwarding through one PDU session. Hardware throughput and handover with queued packets still require qualification. Ethernet PDU sessions remain a future project objective. [User-plane architecture](docs/globex5gs/USER-PLANE-ARCHITECTURE.md) · [Validation results](docs/globex5gs/UPF-V2-PERFORMANCE.md)

## Upstream and licensing

Globex5GS incorporates work by Sukchan Lee and the Open5GS contributors. The inherited source notices, [license](LICENSE), and [third-party attribution](debian/copyright) describe the applicable terms. The core is AGPL-3.0-or-later. Review the [licensing notes](docs/globex5gs/PROJECT.md#licensing-and-distribution) before distribution.

The [upstream documentation](https://open5gs.org/open5gs/docs/), [community discussions](https://github.com/open5gs/open5gs/discussions), and [contributor agreement](https://open5gs.org/open5gs/cla/) apply to the original project. The original developers also describe [upstream sponsorship](https://open5gs.org/#sponsors) and [commercial support for Open5GS](https://open5gs.org/open5gs/support/).
