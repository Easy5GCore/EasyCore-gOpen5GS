# EasyCore-gOpen5GS testing

## Inherited tests

See [DEVELOPMENT.md](DEVELOPMENT.md) for the build and isolated MongoDB setup and [BASELINE.md](BASELINE.md) for Phase 0 results. The checked-out build registers `attach` in the `epc` suite and `registration` in the `5gc` suite. The Meson `unit` suite includes an SCTP socket test. Several integration tests share addresses and provision fixtures in MongoDB, so run them in the disposable test environment and retain Meson's test log outside the checkout.

The inherited [EPC simple attach case](../../tests/attach/simple-test.c) requests IPv4v6 and tests both IP families over one bearer on Linux. Its [GUTI reattach case](../../tests/attach/guti-test.c) includes an IPv4-only default bearer. The [5G slice suite](../../tests/slice/same-dnn-test.c) establishes IPv4-only sessions and exercises IPv4 traffic.

## Current UPF regression coverage

- Run `meson test -C "$BUILD" --suite unit --print-errorlogs` for the core suites, including PFCP rule updates and the UPF and SGW-U native forwarding snapshot checks on Linux. Run EPC attach and the IPv4, IPv6 and IPv4v6 5G registration cases in the isolated compatibility lab. These are separate from native worker validation. [Lab setup](DEVELOPMENT.md#private-mongodb-and-tests)
- Exercise native fixed steering with the one-session ordering and 32-worker fixtures. The 32-worker case checks real uplink and downlink traffic on all workers. The multicast fixture can run on a 32-worker configuration and still validates replication through the owner. [Worker commands](../../tests/performance/README.md#check-the-32-worker-limit) · [Multicast fixture](MULTICAST.md#reproduce-validation)
- The integration run passed seven Meson unit targets, EPC attach, readiness-gated 5G registration, the 32-worker coverage fixture and staged installation. The earlier Phase 0.8 stock-suite failures and remaining qualification gates are recorded separately. [Validation record](UPF-V2-PERFORMANCE.md)

## Phase 0.5 network regression coverage

- `upf-unit` allocates all 1,021 dynamic IPv4 addresses from the default `/22`, verifies their order and checks exhaustion. This covers exclusion of the network, gateway and broadcast addresses. [UPF context tests](../../tests/unit/upf-context-test.c)
- `attach` checks the assigned IPv4 address and decodes both DNS values from the EPS bearer response's IPCP options. `registration` exercises the IPv4v6, IPv4-only and IPv6-only sessions in `simple-test`, `simple-ipv4-test` and `simple-ipv6-test`, respectively. Each case checks the DNS containers and sends user-plane traffic for the selected mode. The IPv6-only case requests an IPv6 DNS server and expects no DNS address in the default profile. The laboratory checks provisioning over NAS, with no network path to the enterprise resolvers. [EPC attach test](../../tests/attach/simple-test.c) · [5G registration test](../../tests/registration/simple-test.c) · [Phase 0.5 results](PHASE-0.5.md)
- The isolated runner uses the built UPF's tunnel identity and the IPv4 and IPv6 gateway CIDRs in generated `sample.yaml`. It supports the Phase 0 Open5GS build and the Phase 0.5 EasyCore-gOpen5GS build. [Runner](run-baseline-tests.sh)

## Experimental networking

Phase 0.6 provides additional isolated Linux fixtures for active trusted LAN policy, scoped discovery and a three-session 5G multicast test with N3/N6 captures and an optional benchmark. Run these separately from the stock suite. [Commands](MULTICAST.md#reproduce-validation) · [Observed results](PHASE-0.6.md)

The Phase 0 workstation ran Ubuntu 22.04.5 LTS in WSL2 with Linux `6.18.33.2-microsoft-standard-WSL2`. The smoke test used a private mount and network namespace. Within it, two endpoint namespaces represented a UE and a data-network server. VLAN 107 spanned two veth pairs and an isolated software bridge. The lab only used its own virtual interfaces and documentation address ranges.

| Capability | Phase 0 result |
| --- | --- |
| `/dev/net/tun`, TUN and TAP | Character device `10:200` present. Created both TUN and TAP interfaces. |
| Namespaces, veth and bridging | Created the outer lab namespace, two endpoint namespaces and a bridge with two veth pairs. Both bridge ports reached forwarding state. |
| IEEE 802.1Q and dual stack | Configured VLAN 107 on both veth endpoints. IPv4 and IPv6 peer pings each received two replies. |
| DHCP infrastructure | `dnsmasq` and `dhclient` completed discover, offer, request and acknowledgement across the VLAN. The client received a lease in `192.0.2.100–192.0.2.110`. |
| SCTP | A socket pair exchanged an echo across the bridge on SCTP port 38412. |
| Capture and dissection | `tcpdump` captured two synthetic UDP packets on the VLAN 107 trunk with zero kernel drops. `tshark` decoded a GTP-U Echo Request on port 2152 and a PFCP Heartbeat Request on port 8805. |

Validation used no RAN, host uplink, enterprise LAN, NAT, host routes, or production subscriber data. The probe needs root privileges for interface and namespace creation. Its processes, leases, captures and mount points are temporary. Kernel modules may load on demand for the lifetime of the WSL2 VM. There are no persistent sysctl or module configuration changes.

Network probe package versions were `iproute2` 5.15.0-1ubuntu2.2, `iputils-ping` 3:20211215-1ubuntu0.1, `python3` 3.10.6-1~22.04.1, `dnsmasq-base` 2.91-0ubuntu0.22.04.2, `isc-dhcp-client` 4.4.1-2.3ubuntu2.4, `tcpdump` 4.99.1-3ubuntu0.2 and `tshark` 3.6.2-2. The SCTP probe used Python's socket interface directly.

### Reproduce the isolated smoke test

Run from a Bash shell in the development Linux environment after setting up [DEVELOPMENT.md](DEVELOPMENT.md). The smoke test uses `iproute2`, `iputils-ping`, `python3`, `dnsmasq-base`, `isc-dhcp-client`, `tcpdump` and `tshark`. The private `/run` holds the namespace handles and transient artifacts. The DHCP client uses a synthetic host name and a no-op lease script.

```bash
sudo unshare --mount --propagation private --net bash <<'LAB'
set -euo pipefail
mount -t tmpfs -o mode=0755,size=16m tmpfs /run
cleanup() {
    for ns in ue dn; do
        for pid in $(ip netns pids "$ns" 2>/dev/null); do
            kill "$pid" 2>/dev/null || true
        done
        ip netns del "$ns" 2>/dev/null || true
    done
}
trap cleanup EXIT

test -c /dev/net/tun
ip tuntap add tun0 mode tun
ip tuntap add tap0 mode tap
ip -details link show tun0
ip -details link show tap0
ip link add br0 type bridge
ip link set br0 up

for ns in ue dn; do
    ip netns add "$ns"
    ip link add "${ns}edge" type veth peer name "${ns}0" netns "$ns"
    ip link set "${ns}edge" master br0
    ip link set "${ns}edge" up
    ip -n "$ns" link set lo up
    ip -n "$ns" link set "${ns}0" up
    ip -n "$ns" link add link "${ns}0" name "${ns}0.107" type vlan id 107
    ip -n "$ns" link set "${ns}0.107" up
done
bridge link show
ip -n ue -details link show ue0.107
ip -n dn addr add 192.0.2.1/24 dev dn0.107
ip -n dn addr add 2001:db8:50::1/64 dev dn0.107 nodad
ip -n ue addr add 2001:db8:50::2/64 dev ue0.107 nodad
ip netns exec ue ping -6 -c 2 -W 2 2001:db8:50::1

ip netns exec dn dnsmasq --no-daemon --conf-file=/dev/null --port=0 \
    --interface=dn0.107 --bind-interfaces --user=root --group=root \
    --dhcp-range=192.0.2.100,192.0.2.110,255.255.255.0,2m \
    --dhcp-option=3 --dhcp-option=6 --dhcp-leasefile=/run/easycore-leases &
sleep 1
printf '%s\n' 'send host-name "easycore-test-ue";' > /run/easycore-dhclient.conf
ip netns exec ue timeout 15 dhclient -4 -1 -v \
    -cf /run/easycore-dhclient.conf -sf /bin/true -lf /run/easycore-client.leases \
    -pf /run/easycore-client.pid ue0.107 > /run/easycore-dhcp.txt 2>&1 ||
    { cat /run/easycore-dhcp.txt; exit 1; }
cat /run/easycore-dhcp.txt
dhcp_addr=$(sed -n 's/^bound to \([0-9.]*\) -- .*/\1/p' /run/easycore-dhcp.txt)
[[ "$dhcp_addr" =~ ^192\.0\.2\.(10[0-9]|110)$ ]]
ip -n ue addr add "$dhcp_addr/24" dev ue0.107
ip netns exec ue ping -4 -c 2 -W 2 192.0.2.1

ip netns exec dn timeout 10 python3 - <<'PY' &
import socket

with socket.socket(socket.AF_INET, socket.SOCK_STREAM, socket.IPPROTO_SCTP) as listener:
    listener.bind(("192.0.2.1", 38412))
    listener.listen()
    connection, _ = listener.accept()
    with connection:
        connection.sendall(connection.recv(1))
PY
sctp_pid=$!
sleep 1
ip netns exec ue timeout 6 python3 - <<'PY'
import socket

with socket.socket(socket.AF_INET, socket.SOCK_STREAM, socket.IPPROTO_SCTP) as client:
    client.connect(("192.0.2.1", 38412))
    client.sendall(b"A")
    assert client.recv(1) == b"A"
    print("SCTP echo verified")
PY
wait "$sctp_pid"

timeout 12 tcpdump -i ueedge -nn -U -s 0 -w - -c 2 \
    'vlan and udp and (dst port 2152 or dst port 8805)' > /run/easycore.pcap &
capture_pid=$!
sleep 1
ip netns exec ue python3 - <<'PY'
import socket

with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
    # Synthetic GTP-U Echo Request and PFCP Heartbeat Request.
    sender.sendto(bytes.fromhex("320100040000000000010000"), ("192.0.2.1", 2152))
    sender.sendto(bytes.fromhex("2001000c0000010000600004ed8d9a00"), ("192.0.2.1", 8805))
PY
wait "$capture_pid"
for protocol in gtp pfcp; do
    runuser -u nobody -- tshark -n -r /run/easycore.pcap \
        -Y "$protocol && vlan.id == 107" -T fields -e _ws.col.Protocol -e _ws.col.Info | grep .
done
LAB
```

## UE and gNB simulator assessment

Documentation and source were checked on 2026-11-26. The following capabilities are documented or visible in source. Phase 0 did not run a simulator against EasyCore-gOpen5GS.

| Tool | Ethernet PDU evidence and appropriate use |
| --- | --- |
| OpenAirInterface NR UE and gNB with RFsim | The inspected `develop` revision exposes `Ethernet` in nrUE PDU configuration and presents the session as an `oaitap` device. Its Ethernet feature change describes an RFsim test with the OAI core. This is the lead candidate for independent UE/gNB interoperability testing once EasyCore-gOpen5GS implements an Ethernet session. [Pinned nrUE documentation](https://github.com/openairinterface/openairinterface5g/blob/75d439de6f4fb37c7e53b21774273f172f18cecb/doc/runmodem-nrue.md) · [Ethernet implementation change](https://gitlab.eurecom.fr/oai/openairinterface5g/-/merge_requests/3769) |
| Stock UERANSIM | The inspected stock UE session establishment path accepts IPv4 only. The proposed TAP/Ethernet support was still an open pull request. Stock UERANSIM is useful for IPv4 regressions. A pinned review of the patch would be a possible fallback for Ethernet interoperability work. [Pinned UE establishment code](https://github.com/aligungr/UERANSIM/blob/4f45e18f80b0684f7d6e29f1fea0f579e9243d68/src/ue/nas/sm/establishment.cpp#L50-L55) · [TAP pull request](https://github.com/aligungr/UERANSIM/pull/783) |
| PacketRusher | Its documented UE session choices are IPv4, IPv6 and IPv4v6. These cover independent IP regression candidates. [Session type documentation](https://github.com/HewlettPackard/PacketRusher#ipv6-and-dual-stack-pdu-sessions) |
| SD-Core gNBSim | Supports UE registration, NAS/NGAP procedures and IP ICMP data-plane probes. Its feature list gives no Ethernet PDU or TAP support. [Supported features](https://github.com/omec-project/gnbsim#supported-features) |
| Simu5G | Version 1.8.0 release notes describe modeled Ethernet sessions, Ethernet bridges and VLAN match fields. Its simulation is useful for scenario design. Interoperability through live N2, N3 or N4 is unverified. [Simu5G release notes](https://github.com/Unipisa/Simu5G/blob/master/WHATSNEW.md#v180-2026-10-07) |
| Amarisoft LTE UE and NR Simulator | The vendor documents `ethernet` as a valid 5G session type for the UE. Which options are present depends on the licensed version. This is a possible commercial cross-check if a compatible entitlement is already available. [UE simulator configuration reference](https://tech-academy.amarisoft.com/lteue.doc#UE-configuration) |

For protocol-level coverage, extend the existing registration fixture in `tests/registration/` and use its NAS, NGAP and GTP helpers under `tests/common/`. Plan first around observable results at N1/N2 for negotiation, N4 for PFCP rule installation and cleanup, and N3/N6 for frame forwarding and policy. Independent tests should cover DHCP from the data-network namespace, ARP, IPv6 Neighbor Discovery, broadcast/multicast, VLAN handling and session isolation, alongside IPv4, IPv6 and IPv4v6 regressions. [ARCHITECTURE.md](ARCHITECTURE.md)

Keep disposable MongoDB contents, generated subscriber credentials, private NF and simulator configs, and captures in a private workspace path outside Git. A future physical Nokia AirScale test requires explicit authorization and an isolated lab PLMN and data network.
