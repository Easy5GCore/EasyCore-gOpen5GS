#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 || $EUID -ne 0 || $$ -ne 1 ||
    $(ip -o link show | cut -d: -f2 | xargs) != lo ]]; then
    echo "Run this test in a new root mount, network and PID namespace with argument nft or iptables." >&2
    exit 2
fi
backend=$1
if [[ $backend != nft && $backend != iptables ]]; then
    echo 'Expected nft or iptables.' >&2
    exit 2
fi

repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
mount -t tmpfs -o mode=0755 tmpfs /run
export PYTHONDONTWRITEBYTECODE=1
relay_pid=
cleanup() {
    if [[ -n $relay_pid ]]; then
        kill "$relay_pid" 2>/dev/null || true
        wait "$relay_pid" || true
    fi
}
trap cleanup EXIT
ip netns add trusted-peer
ip netns add trusted-ue
ip link set lo up
ip link add lab-lan type veth peer name peer0 netns trusted-peer
ip link set lab-lan up
ip -n trusted-peer link set peer0 up
ip tuntap add name ecgtun mode tun
ip link set ecgtun up
ip addr add 10.30.100.1/22 dev ecgtun
ip addr add 192.0.2.1/24 dev lab-lan
ip -6 addr add 2001:db8:cafe::1/48 dev ecgtun nodad
ip -6 addr add 2001:db8:100::1/64 dev lab-lan nodad
ip -n trusted-peer addr add 192.0.2.9/24 dev peer0
ip -n trusted-peer -6 addr add 2001:db8:100::9/64 dev peer0 nodad
ip -n trusted-peer route add 10.30.100.0/22 via 192.0.2.1 dev peer0
ip -n trusted-peer -6 route add 2001:db8:cafe::/48 via 2001:db8:100::1 dev peer0
ip netns exec trusted-ue ip tuntap add name ue0 mode tun
ip -n trusted-ue link set ue0 up
ip -n trusted-ue addr add 10.30.100.2/22 dev ue0
ip -n trusted-ue -6 addr add 2001:db8:cafe::2/48 dev ue0 nodad
ip -n trusted-ue route add 192.0.2.0/24 via 10.30.100.1 dev ue0
ip -n trusted-ue -6 route add 2001:db8:100::/64 via 2001:db8:cafe::1 dev ue0
sysctl -q -w net.ipv4.ip_forward=1 net.ipv6.conf.all.forwarding=1

cat >/run/upf.yaml <<'YAML'
upf:
  session:
    - {dev: ecgtun, dnn: internet, subnet: 10.30.100.0/22}
    - {dev: ecgtun, dnn: internet, subnet: '2001:db8:cafe::/48'}
  multicast:
    - {dev: ecgtun, dnn: internet, ipv4: true, ipv6: true}
YAML
cat >/run/trusted-lan.yaml <<YAML
enabled: true
upf_config: /run/upf.yaml
domains:
  - name: synthetic
    dnn: internet
    ue_interface: ecgtun
    lan_interface: lab-lan
    ue_prefixes: [10.30.100.0/22, '2001:db8:cafe::/48']
    lan_prefixes: [192.0.2.0/24, '2001:db8:100::/64']
    ipv4: true
    ipv6: true
firewall:
  backend: $backend
YAML
if [[ $backend == nft ]]; then
    cat >>/run/trusted-lan.yaml <<'YAML'
  forward: [[inet, fixture, forward]]
  postrouting: [[inet, fixture, postrouting]]
YAML
    nft -f - <<'NFT'
table inet fixture {
    chain forward {
        type filter hook forward priority filter; policy drop;
        iifname "lo" accept comment "unrelated forward rule"
    }
    chain postrouting {
        type nat hook postrouting priority srcnat; policy accept;
        oifname "lab-lan" masquerade comment "existing IPv4 and IPv6 NAT"
    }
}
NFT
    nft list table inet fixture >/run/firewall-before
else
    for firewall in iptables ip6tables; do
        "$firewall" -P FORWARD DROP
        "$firewall" -A FORWARD -i lo -j ACCEPT
        "$firewall" -t nat -A POSTROUTING -o lab-lan -j MASQUERADE
    done
    { iptables -S; iptables -t nat -S; ip6tables -S; ip6tables -t nat -S; } >/run/firewall-before
fi

python3 "$repo/tests/trusted-lan/network_test.py" blocked
python3 "$repo/misc/trusted-lan/relay.py" /run/trusted-lan.yaml --check
sed 's/dev: ecgtun, dnn: internet/substitute: ecgtun, dnn: internet/' /run/upf.yaml >/run/implicit-tun.yaml
if python3 "$repo/misc/trusted-lan/relay.py" /run/trusted-lan.yaml --upf-config /run/implicit-tun.yaml --check; then
    echo 'An implicit UPF tunnel binding was accepted.' >&2
    exit 1
fi
python3 "$repo/misc/trusted-lan/relay.py" /run/trusted-lan.yaml >/run/relay-log 2>&1 &
relay_pid=$!
for _ in {1..50}; do
    if grep -q 'trusted LAN active' /run/relay-log; then
        break
    fi
    if ! kill -0 "$relay_pid" 2>/dev/null; then
        cat /run/relay-log
        exit 1
    fi
    sleep 0.1
done
cat /run/relay-log
grep -q 'trusted LAN active' /run/relay-log
python3 "$repo/tests/trusted-lan/network_test.py"
python3 "$repo/tests/trusted-lan/network_test.py" applications

kill -TERM "$relay_pid"
wait "$relay_pid"
relay_pid=
cat /run/relay-log
if grep -q 'kernel multicast filter unavailable' /run/relay-log; then
    echo 'The lab could not verify the kernel socket filter.' >&2
    exit 1
fi
grep -Eq 'multicast: received=[0-9]+ to_lan=2 to_ue=2 policy_drop=[1-9][0-9]*' /run/relay-log
python3 "$repo/misc/trusted-lan/relay.py" /run/trusted-lan.yaml --cleanup
if [[ $backend == nft ]]; then
    nft list table inet fixture >/run/firewall-after
else
    { iptables -S; iptables -t nat -S; ip6tables -S; ip6tables -t nat -S; } >/run/firewall-after
fi
diff -u /run/firewall-before /run/firewall-after
python3 "$repo/tests/trusted-lan/network_test.py" blocked
echo "Trusted LAN $backend policy removed, fixture policy unchanged."
