---
title: EasyCore-gOpen5GS Quickstart
---

EasyCore-gOpen5GS provides LTE EPC and 5G SA core functions for private networks. It is a fork of Open5GS. The original core diagrams and protocol descriptions remain available in the [upstream documentation](https://open5gs.org/open5gs/docs/guide/01-quickstart/).

Follow the [EasyCore-gOpen5GS installation and migration guide]({{ '/easycore/INSTALLATION.md' | relative_url }}) for the source install, service names, database, WebUI, and co-installation considerations. The fork's daemon commands begin with `globex5gs-`. The default IPv4 UE network is `10.30.100.0/22`, with `10.30.100.1/22` on `glbxtun`. The SMF advertises UE DNS `10.20.100.6` and `10.20.100.7`, in that order. Linux forwarding and administrator-managed NAT are independent.

Keep the experimental core on its own lab network, PLMN, and subscriber database. Review the [isolated lab setup]({{ '/easycore/TESTING.md' | relative_url }}) before starting network functions.
