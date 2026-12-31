# Ethernet PDU session discovery

EasyCore-gOpen5GS aims to let compatible 5G SA UEs exchange Ethernet frames with an enterprise data network. The target use cases include external DHCP, unicast, broadcast and multicast, VLAN integration, and operation without mandatory NAT. Existing IPv4, IPv6 and IPv4v6 sessions are regression requirements.

The Phase 0 source review found protocol definitions for Ethernet and an IP-oriented TAP path. The application-level session selection, establishment, rule processing and forwarding paths do not provide an end-to-end Ethernet PDU session. [Architecture findings](ARCHITECTURE.md)

## Specifications for Phase 1

These Release 18 editions are reading references. Phase 1 should select and record the applicable release and exact edition of each specification after checking the target UE and Nokia AirScale software compatibility.

| 3GPP specification | Where to start |
| --- | --- |
| TS 23.501, 5GS system architecture | §5.6.10.2 for Ethernet session behavior, N6, allowed and learned MAC addresses, SSC modes, and optional ARP and IPv6 neighbor solicitation handling. [ETSI V18.10.0](https://www.etsi.org/deliver/etsi_ts/123500_123599/123501/18.10.00_60/ts_123501v181000p.pdf) |
| TS 23.502, 5GS procedures | §4.3.2.2.1 for non-roaming establishment. Read the related modification, release and service request procedures for resource lifecycle and downlink buffering. [ETSI V18.9.0](https://www.etsi.org/deliver/etsi_ts/123500_123599/123502/18.09.00_60/ts_123502v180900p.pdf) |
| TS 24.501, 5GS NAS | §6.4.1 for establishment, accepted and rejected procedures. Cross-reference the 5GSM request, accept and reject definitions, the PDU session type and PDU Address IEs, and the applicable QoS rule and packet filter encodings. [ETSI V18.10.0](https://www.etsi.org/deliver/etsi_ts/124500_124599/124501/18.10.00_60/ts_124501v181000p.pdf) |
| TS 29.244, PFCP | §5.13 for Ethernet traffic handling, filters, MAC reporting and optional proxying. Cross-reference rule provisioning, applicable feature indicators, and the relevant grouped IEs and message tables. [ETSI V18.9.0](https://www.etsi.org/deliver/etsi_ts/129200_129299/129244/18.09.00_60/ts_129244v180900p.pdf) |
| TS 29.281, GTPv1-U | §5.2.2.7 for the PDU Session Container extension, and the G-PDU procedures for payload transport, TEID behavior and error handling. [ETSI V18.2.0](https://www.etsi.org/deliver/etsi_ts/129200_129299/129281/18.02.00_60/ts_129281v180200p.pdf) |
| TS 29.561, external data-network interworking | §14 for 5GS interworking with an Ethernet data network over N6. [ETSI V18.5.0](https://www.etsi.org/deliver/etsi_ts/129500_129599/129561/18.05.00_60/ts_129561v180500p.pdf) |
| TS 38.413 and TS 38.415, NG-RAN protocols | Use TS 38.413 for N2 PDU Session Resource Setup and its PDU Session Type IE. Use TS 38.415 for QFI and the N3 PDU Session Container contents. [TS 38.413 V18.9.0](https://www.etsi.org/deliver/etsi_ts/138400_138499/138413/18.09.00_60/ts_138413v180900p.pdf) · [TS 38.415 V18.2.0](https://www.etsi.org/deliver/etsi_ts/138400_138499/138415/18.02.00_60/ts_138415v180200p.pdf) |

## Design questions to resolve

- **Provisioning and signaling.** Determine allowed and default type behavior per subscriber, DNN and S-NSSAI, applicable SSC modes, and standard rejection behavior. Trace which current procedures depend on UE IP allocation or PDU Address encoding and define how Ethernet proceeds through N1, N2 and policy authorization.
- **PFCP and lifecycle.** Identify which Ethernet PFCP IEs, UPF feature indicators, rule precedence and QoS behaviors are required for the first supported profile. Specify rule creation, updates, removal, buffering, notification and recovery on partial failure or restart.
- **N6 forwarding.** Evaluate attachment of an isolated Layer 2 domain to the UPF. Define forwarding and isolation boundaries, MAC ownership and learning, unknown unicast and broadcast/multicast handling, tag preservation or mapping, frame size and MTU, and the interaction with ARP and IPv6 neighbor discovery. Test external DHCP over the selected Layer 2 path with a laboratory DHCP server.
- **Isolation and validation.** Decide how to limit source MAC spoofing, MAC table growth, and cross-DNN or cross-VLAN forwarding, then define negative tests. Use protocol-level test peers to verify negotiated PDU type, N2/N4 state and bidirectional Ethernet frames before arranging radio lab tests. Keep regression cases for all three IP types, including sessions concurrent with Ethernet.
- **Interoperability.** Obtain the exact UE/modem and Nokia AirScale software versions and evidence of Ethernet PDU support before defining the radio test matrix. Exercise only the separate experimental core, PLMN and isolated test network with the required authorization. [Lab and simulator status](TESTING.md)
