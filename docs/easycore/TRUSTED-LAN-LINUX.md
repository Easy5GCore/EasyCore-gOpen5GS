# Linux trusted LAN integration

The optional `globex5gs-trusted-land.service` joins only the named UE TUN and the named LAN interface of each domain. Select a dedicated lab LAN link or VLAN. Define disjoint UE and LAN prefixes that are directly attached to those links. The helper checks the matching UPF DNN, TUN, session prefixes and multicast settings before installing policy. Configure the UPF session entry explicitly with its `dev` and `dnn`, including when it uses the usual `glbxtun` name. A tunnel used by the domain needs an exclusive UPF mapping.

## Unicast and firewall ownership

Linux routes valid unicast between the configured prefixes in either direction and between UEs on the same TUN. Clients and LAN routers need return routes to the UE prefixes via the UPF host. Enable the relevant Linux forwarding settings using [FORWARDING.md](FORWARDING.md). The helper checks forwarding and live interfaces without writing sysctls, changing routes, or enrolling any other device.

Select the backend and owner chains that apply to the authorized routing path. The firewall rules match interface pairs and source and destination prefixes, accept all routed IP protocols and ports within the declared scope, and reject wrong-prefix traffic on the protected pairs. The service tags its rules `globex5gs.trusted-lan` and removes them on graceful stop. The same configuration can run `relay.py FILE --cleanup` after an interrupted process. Use the old configuration for cleanup if chain names have changed.

- **nftables.** Select existing `type filter hook forward` base chains and any existing `type nat hook postrouting` base chains that would source-NAT these routes. The helper inserts only scoped entries into those chains in one transaction. A verdict in one base chain does not override a later base chain. Include or reconcile each relevant policy and NAT chain before activating the service. Set `postrouting: []` explicitly when no NAT policy applies. [nftables base chain evaluation](https://wiki.nftables.org/wiki-nftables/index.php/Configuring_chains)
- **iptables.** Select `backend: iptables` for the site's existing `iptables` and `ip6tables` backends. The helper uses the built-in `FORWARD` and `POSTROUTING` chains. The forward rules match both interfaces and prefixes. The NAT exemptions match the egress interface and both prefixes because iptables POSTROUTING has no ingress interface matcher. Avoid overlapping independent fw4, firewalld, Docker, or nftables base chains unless their owners have reconciled the route.
- **Existing flows.** Validate NAT exemption with a fresh flow after enabling it. Earlier connection tracking entries keep their existing translation until they expire. The helper never flushes connection tracking.

## Multicast scope

The Linux relay forwards ordinary routed IPv4 and IPv6 multicast between the named links. The data packet and IP source are preserved and TTL or hop limit is decremented exactly once at this boundary. Unicast continues through the Linux firewall independently of the domain multicast flags. The relay blocks IPv4 `224.0.0.0/24` and IGMP, IPv6 non-routable scopes and link-control ICMPv6, invalid sources, and packets whose TTL or hop limit already prevents routing. It excludes multicast fragments and oversized packets. It ignores locally transmitted copies and uses a fixed interface pair per domain.

An attached Linux socket filter keeps unicast out of the relay receive queue. When the kernel cannot attach the filter, the helper logs the fallback and still enforces all packet checks in userspace. The helper requests a 1 MiB receive buffer per socket. Linux applies its normal cap and accounting, which on the test system reported 2 MiB per socket and up to 4 MiB for the two receive queues per multicast domain. The helper reads up to 32 packets per socket-readiness event and reports changed counters every minute and upon shutdown. Counters include packets read by the helper, both forwarding directions, scope or validation drops, immediate egress errors, and kernel receive-queue drops on the TUN and LAN. Switch drop counters remain separate.

Only the explicit discovery proxy handles enabled link-local services. Transient IPv6 discovery can be configured with a specific `ff12` group and UDP port, such as `ff12::fd00:1234` on port 7410. This policy excludes group IDs below `0x100` and IDs from `0xff000000` onward using the low 32 bits. Transient groups require hop limit 1. Ordinary administratively scoped IPv4 multicast still requires TTL at least 2 to cross the routed boundary. [IPv6 group identifiers](https://www.rfc-editor.org/rfc/rfc3307) · [IPv6 multicast allocation update](https://www.rfc-editor.org/info/rfc10028)

Generic multicast is best effort and does not implement per-host group membership, IGMP/MLD proxying, or a multicast routing protocol. Ethernet receive membership allows the port to receive multicast already delivered to it. An external switch with IGMP/MLD snooping may require configured multicast-router ports, an active querier, or static multicast forwarding to deliver those frames to the UPF host. Verify the actual switch and VLAN in the authorized lab. No Ethernet bridge or broadcast relay is created. [IGMP and MLD snooping considerations](https://www.rfc-editor.org/rfc/rfc4541)

## Isolated validation

Run from the repository in a disposable Linux namespace. The test requires root inside that namespace, PyYAML, iproute2, and the chosen Netfilter userspace tools.

```bash
for backend in nft iptables; do
    sudo unshare --mount --propagation private --net --pid --fork --kill-child --mount-proc \
        bash tests/trusted-lan/network-test.sh "$backend"
done
```

The test uses TUN devices and a veth pair with synthetic IPv4 and IPv6 hosts. It validates transit and same-TUN unicast using IP protocol 253. Both Linux peers also initiate TCP and UDP connections and verify source preservation with an existing MASQUERADE rule. The test checks bidirectional multicast, hop decrement, source spoof rejection, link-local control group exclusion, absent duplicate traffic, validation of the UPF tunnel binding, and exact restoration of the existing firewall rules after stop and cleanup.

An isolated IPv4 microbenchmark offered 24,000 UDP datagrams per direction at 6,000 packets/s with a 1,200-byte payload. An instrumented comparison measured 1,077 TUN-side and 664 LAN-side kernel ingress drops with 212,992-byte receive queues. With the 1 MiB per-socket request, Linux reported 2 MiB and all 24,000 datagrams arrived in each direction with zero receive-queue drops. This is a local WSL TUN/veth measurement at a selected offered rate.
