# Trusted LAN and IP multicast

Phase 0.6 adds an opt-in routed LAN profile for ordinary IP PDU sessions. Each explicitly selected DNN and UE TUN has its own domain. A default installation leaves the helper disabled and retains the Phase 0.5 addressing, DNS and forwarding defaults. Routed IP sessions and discovery reflection do not form a shared Ethernet broadcast domain. Each recipient uses its own GTP-U tunnel and radio resources. The implementation provides no 3GPP Multicast-Broadcast Services.

## Inherited UPF behavior

At Phase 0.5 commit `7f36a522e9443b76f299ac90c1a0e34c5b640c2c`, downlink first looked up the packet's destination in the UE IP index. A multicast address has no entry there, so a packet could be dropped before reaching the legacy handler. That handler supported only IPv6, returned after selecting one session and lacked ingress TUN, DNN and scope checks. It provided no general uplink path, per-recipient PDR selection, URR accounting or idle downlink notification. [Phase 0.5 UPF source](https://github.com/Easy5GCore/EasyCore-gOpen5GS/blob/7f36a522e9443b76f299ac90c1a0e34c5b640c2c/src/upf/gtp-path.c)

Replace an existing `global.parameter.multicast` opt-in with one or more explicit `upf.multicast` domains. The legacy flag alone no longer enables replication.

## Packet paths

- **Unicast.** Linux routes between configured prefixes and allows connections initiated by either side. The helper installs scoped forwarding and source-NAT exemption rules in the administrator-selected firewall chains. The forwarding rules accept every valid IP protocol and port within the declared scope. The host input firewall and existing UPF address ownership and PFCP checks still apply.
- **Routed multicast.** The Linux helper receives packets on each explicitly configured LAN and TUN pair. It validates source prefixes and multicast scope, decrements the routed hop field, updates the IPv4 header checksum and sends to the other link. Routable application groups have no port or group allowlist. IGMP and IPv6 link-control ICMP are excluded. LAN-to-UE traffic reaches the UPF on the trusted TUN. UE-to-LAN traffic leaves through the existing validated TUN path.
- **UPF replication.** Classification precedes destination UE lookup. A recipient must own an address of the packet family on the same configured DNN and TUN and have applicable downlink forwarding policy. The UPF matches PDRs against the original packet and uses the recipient's FAR, QFI, QER gate and URRs. It uses the existing GTP-U send, buffer and report paths. Each copy has independent storage. UE-to-UE replication excludes the sender and decrements the routed hop field once.
- **Link-local discovery.** A UDP proxy handles enabled services on the two links. mDNS sends from the proxy address on the destination link with hop value 255. It preserves DNS record data and service types, and handles multicast replies, solicited QU replies and legacy unicast queries through bounded pending state. Advertised endpoints retain their addresses. Services that advertise only IPv6 link-local addresses remain inaccessible from the other routed link.

## Configure an isolated trusted LAN

Choose a dedicated LAN interface or VLAN. Give each trusted TUN an exclusive DNN mapping and use disjoint LAN and UE prefixes. Configure corresponding DNN and pool settings in SMF and authorize the DNN in subscriber provisioning. Keep management, IMS and WAN networks outside the profile.

Merge the following into the existing `upf` block in `upf.yaml`, retaining its GTP-U, PFCP and metrics settings.

~~~yaml
upf:
  session:
    - subnet: 10.30.100.0/22
      gateway: 10.30.100.1
      dev: glbxtun
      dnn: internet
    - subnet: 2001:db8:cafe::/48
      gateway: 2001:db8:cafe::1
      dev: glbxtun
      dnn: internet
  multicast:
    - dev: glbxtun
      dnn: internet
      ipv4: true
      ipv6: true
      mdns: true
      discovery:
        - {group: 'ff02::c', udp_port: 1900}
        - {group: 'ff02::c', udp_port: 3702}
        - {group: 'ff12::fd00:1234', udp_port: 7410}
~~~

Set the matching profile in `/etc/globex5gs/trusted-lan.yaml`. The table and chain names below are examples of existing site-owned nftables base chains. Select all relevant forwarding and source NAT chains. Use `postrouting: []` where no applicable source NAT policy exists. Use `firewall: {backend: iptables}` on an iptables-managed host.

~~~yaml
enabled: true
firewall:
  backend: nft
  forward: [[inet, trusted_filter, forward]]
  postrouting: [[inet, trusted_srcnat, postrouting]]
domains:
  - name: enterprise
    dnn: internet
    ue_interface: glbxtun
    lan_interface: lab-vlan
    ue_prefixes: [10.30.100.0/22, '2001:db8:cafe::/48']
    lan_prefixes: [192.0.2.0/24, '2001:db8:60::/64']
    ipv4: true
    ipv6: true
    mdns: true
    discovery:
      - {group: 'ff02::c', udp_port: 1900}
      - {group: 'ff02::c', udp_port: 3702}
      - {group: 'ff12::fd00:1234', udp_port: 7410}
~~~

Bring up both links. Provide return routes for the UE prefixes through the UPF host's LAN address, including at the enterprise gateway where applicable. Confirm that the firewall and any reverse-path checks allow the original addresses. Linux's persistent IP forwarding does not supply multicast routing. The helper sees multicast that reaches the configured port. An external switch with IGMP or MLD snooping may require a multicast-router port, a querier or static forwarding. [Linux forwarding and firewall details](TRUSTED-LAN-LINUX.md)

Native installs require Linux packet sockets, Python 3.10 or later with PyYAML, iproute2 and the site's nftables or iptables tooling. The native Meson install generates a unit and the Debian UPF package ships it and its Python modules. The disabled YAML template is preserved on reinstall. Service activation is explicit. On an authorized target, run `relay.py` with the config path and `--upf-config /etc/globex5gs/upf.yaml --check`, using the installed Python script in the EasyCore-gOpen5GS private library directory. Restart UPF after changing its profile, and run `systemctl enable --now globex5gs-trusted-land.service` so it will also start after reboot. Restart the helper after a firewall reload that replaces its site-owned chains.

For rollback, disable and stop the service, remove the matching UPF multicast stanza and restart UPF. If a process was killed before cleanup, run the installed helper with the same former site profile and `--cleanup`. Preserve the deployment's other forwarding and firewall rules.

## Discovery and application compatibility

Routable IPv4 SSDP and IPv6 application multicast cross the relay when the sender uses a sufficient TTL or scope. Standard link-local IPv6 SSDP and WS-Discovery, IPv4 and IPv6 LLMNR, and custom transient IPv6 application groups require explicit group and port configuration. LLMNR exposes name resolution to the configured peer link. IPv4 `224.0.0.0/24` is reserved for local network control except for the explicitly supported discovery services. Arbitrary IPv4 multicast with TTL 1 stays local. DHCP, UDP broadcast, Neighbor Discovery and routing control traffic are not reflected. Flooding does not depend on membership. This implementation does not include IGMP/MLD membership tracking.

The mDNS proxy transports arbitrary service names and DNS record types without a service-type allowlist. Hosts continue to own cache expiration and service withdrawal. Avahi was able to join both mDNS groups on a Linux TUN with its point-to-point option enabled. Its documented reflector mode loses the unicast-reply bit, and it does not cover arbitrary configured discovery groups. [Avahi reflector behavior](https://github.com/avahi/avahi/blob/master/man/avahi-daemon.conf.5.xml.in)

Device or application discovery can depend on Wi-Fi binding, UE modem and operating system multicast behavior, or a link-local service address. The proxy currently requires an assigned routable source address for requests from the UE side. A UE that originates discovery only from an IPv6 link-local address will not get cross-link proxying. Where a service advertises only an IPv6 link-local address, configure it to advertise a reachable address before testing connections. Consumer devices and Nokia AirScale interoperability require separate tests.

## Diagnostics and capacity

Check `globex5gs-trusted-land.service` and `globex5gs-upfd.service` with `systemctl status` and `journalctl -u`. Confirm the TUN and LAN link addresses with `ip -details addr`, verify UE routes and inspect the applicable firewall chains. Capture on the LAN interface, TUN and N3 where authorized. The expected N3 inner packet retains the multicast destination, and each recipient's outer tunnel uses its current TEID and QFI. The UPF exports counters with names beginning `globex5gs_upf_multicast_` for ingress, replicas, buffers, drops and errors.

Flooding uses one packet buffer and one N3 transmission per recipient. Fan-out grows linearly with the number of UPF sessions examined. The Linux helper requests a bounded 1 MiB receive buffer per multicast socket, subject to the kernel limit, and logs queue and egress drops. The UPF admits idle multicast up to eight occupied entries in each shared FAR queue to leave headroom for ordinary downlink traffic. Multicast fragments are rejected so a later fragment cannot bypass PDR transport-port checks. Size the application datagram for the deployed path MTU. Keep one relay per domain and review overlapping reflectors to avoid reflection loops. Optional `discovery_rate_limit` in the site domain sets a packets-per-second send budget for discovery proxying. The omission default, `0`, disables that rate limit. Pending transactions and duplicate suppression remain bounded.

The development lab uses a cBPF-filtered packet relay with a fixed pair of interfaces per domain. It requires no changes to host multicast routes. Native multicast routing and IGMP/MLD proxying require coordinated kernel multicast tables, source/group rules and an owner for each interface. Evaluate a mature multicast router before running larger production streams or routing across multiple multicast domains. No external multicast router, querier or switch configuration is applied by EasyCore-gOpen5GS.

## Reproduce validation

Build from a native Linux filesystem with Meson and Ninja using a private install prefix and `-Dinstall_host_configuration=false`. From the source tree, run the fixtures with an existing private MongoDB binary and logs path.

~~~bash
python3 -B tests/trusted-lan/test_discovery.py -v
sudo bash tests/trusted-lan/discovery-netns.sh
for backend in nft iptables; do
  sudo unshare --mount --propagation private --net --pid --fork --kill-child --mount-proc \
    bash tests/trusted-lan/network-test.sh "$backend"
done
bash tests/trusted-lan/run-5g-multicast.sh "$BUILD" "$MONGOD" "$LOGS" --benchmark
~~~

Set `GLOBEX5GS_TEST_UPF_WORKERS=32` to repeat the three-session fixture with the native backend enabled. The fixture uses kernel TUN steering, and multicast and discovery remain on the PFCP owner's exception path. Use the separate fixed-steering fixture to validate native unicast distribution and ordering. [Native lab results](UPF-V2-PERFORMANCE.md#32-worker-follow-up) · [Worker test commands](../../tests/performance/README.md#check-the-32-worker-limit)

The 5G test establishes three synthetic UEs over existing NAS/NGAP and PFCP paths. It captures N3 in `n3.pcap` and LAN traffic in `n6.pcap` under its private log directory. Use `tshark -r n3.pcap -Y 'gtp && udp.dstport == 45971'` for the generic multicast test. The independent discovery test uses real Linux TUNs and veth links for socket-level discovery, including subsequent application TCP connections. [Validation record](PHASE-0.6.md)

## Specifications reviewed

- IPv4 host multicast and group allocations. [RFC 1112](https://www.rfc-editor.org/rfc/rfc1112) · [RFC 5771](https://www.rfc-editor.org/rfc/rfc5771)
- IPv6 multicast scope and group IDs. [RFC 4291](https://www.rfc-editor.org/rfc/rfc4291) · [RFC 3307](https://www.rfc-editor.org/rfc/rfc3307)
- Membership protocols and their replacements. [RFC 3376](https://www.rfc-editor.org/rfc/rfc3376) · [RFC 9776](https://www.rfc-editor.org/rfc/rfc9776) · [RFC 3810](https://www.rfc-editor.org/rfc/rfc3810) · [RFC 9777](https://www.rfc-editor.org/rfc/rfc9777)
- mDNS, DNS-SD and LLMNR. [RFC 6762](https://www.rfc-editor.org/rfc/rfc6762) · [RFC 6763](https://www.rfc-editor.org/rfc/rfc6763) · [RFC 4795](https://www.rfc-editor.org/rfc/rfc4795)
- Per-session PFCP policy and N3 encapsulation. TS 29.244 §5.25 describes an SMF-provisioned IPTV membership model. This trusted LAN profile uses administrative flood domains and the current IP-session PFCP rules. [3GPP TS 29.244](https://www.etsi.org/deliver/etsi_ts/129200_129299/129244/18.09.00_60/ts_129244v180900p.pdf) · [3GPP TS 29.281](https://www.etsi.org/deliver/etsi_ts/129200_129299/129281/18.02.00_60/ts_129281v180200p.pdf)
