# EasyCore-gOpen5GS roadmap

## Phase 0 · Initialization

Establish the Windows development worktree and Linux baseline checkout. Build and test the common fork and upstream commit. Verify an isolated network lab, identify local branch policy and CI options, and document the observed architecture. Review all Phase 0 changes and authorize any commit or push separately.

## Phase 0.5 · Branding and system defaults

Establish EasyCore-gOpen5GS names and private installation paths. Set the default IP pool and UE DNS. Install persistent Linux IPv4 and IPv6 forwarding and verify supported installation paths and existing IP sessions in isolation. Review before publishing changes.

## Phase 0.6 · Trusted LAN access for IP sessions

Validate routed enterprise connectivity, per-session multicast flooding and scoped discovery with the existing IP PDU types in an isolated Linux test network. Scope each profile to explicitly selected interfaces, prefixes and DNNs. [Trusted LAN and multicast guide](MULTICAST.md)

## Phase 0.7 · High-performance user plane

Compare the frozen and optimized user planes under identical one-session loads. Review socket batching, measured queue limits, higher bitrate provisioning and dedicated hardware qualification. [Performance record](PERFORMANCE.md)

## Phase 0.8 · Native multithreaded UPF

The experimental Linux native backend is integrated on `main`. An isolated lab verified up to 32 workers for IPv4 forwarding through one PDU session. Continue qualification of queued-packet transitions, QoS, rule coverage, and hardware throughput before considering broader deployment. [Continuation checklist](UPF-V2-ARCHITECTURE.md#continuation-checklist) · [Verified results and open gates](UPF-V2-PERFORMANCE.md#qualification-gates)

## Phase 1 · Standards research and design

1. Select applicable 3GPP release versions and trace the requirements for Ethernet PDU session negotiation, PFCP rules, GTP-U framing, Ethernet data-network behavior and lifecycle. Use [ETHERNET-PDU.md](ETHERNET-PDU.md) as the starting source index.
2. Specify subscription and DNN configuration, existing IP-session compatibility, AMF/SMF/UPF responsibilities, and expected rejects. Record the data-plane ownership and treatment of MAC learning, broadcast, multicast, VLANs, MTU, and isolated Layer 2 domains.
3. Define acceptance tests for semantic control-plane exchanges and bidirectional L2 forwarding. Include external DHCP, tagged and untagged frames, cleanup, and unaffected IPv4, IPv6, and IPv4v6 paths.
4. Pin and evaluate an Ethernet-capable UE/gNB simulator, beginning with OpenAirInterface RFsim. Define protocol harness alternatives and tie each validation claim to recorded evidence. Establish the prerequisites for a future authorized AirScale lab with a separate PLMN and test UEs.
5. Review the written specification and test plan before discussing implementation or scheduling a deployment.
