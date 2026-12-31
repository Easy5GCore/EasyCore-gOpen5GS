#!/bin/sh
set -eu

if [ "$(uname -s)" != Linux ] || [ "$(id -u)" != 0 ]; then
    echo 'Run this disposable discovery test on Linux with sudo.' >&2
    exit 1
fi

test_directory=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)

# No lab interface, route, account or runtime file is shared with the host.
exec unshare --net --mount --pid --fork --mount-proc --propagation private \
    bash -s -- "$test_directory" <<'NAMESPACE'
set -euo pipefail
test_directory=$1
mount -t tmpfs -o mode=0755 tmpfs /run
name=easycore-discovery
cleanup() {
    ip netns del "$name-cli" 2>/dev/null || true
    ip netns del "$name-ue" 2>/dev/null || true
    ip netns del "$name-lan" 2>/dev/null || true
}
trap cleanup EXIT
ip netns add "$name-ue"
ip netns add "$name-lan"
ip -n "$name-ue" link set lo up
ip -n "$name-lan" link set lo up
ip netns exec "$name-ue" ip tuntap add dev ecgtun mode tun
ip -n "$name-ue" link set ecgtun multicast on up
ip -n "$name-ue" address add 10.30.100.1/22 dev ecgtun
ip -n "$name-ue" -6 address add 2001:db8:cafe::1/48 dev ecgtun nodad
ip -n "$name-ue" link add relaylan type veth peer name peerlan netns "$name-lan"
ip -n "$name-ue" link set relaylan up
ip -n "$name-lan" link set peerlan up
ip -n "$name-ue" address add 192.0.2.1/24 dev relaylan
ip -n "$name-lan" address add 192.0.2.2/24 dev peerlan
ip -n "$name-ue" -6 address add 2001:db8:2::1/64 dev relaylan nodad
ip -n "$name-lan" -6 address add 2001:db8:2::2/64 dev peerlan nodad

ip netns add "$name-cli"
ip -n "$name-cli" link set lo up
ip netns exec "$name-cli" ip tuntap add dev uetun mode tun
ip -n "$name-cli" link set uetun multicast on up
ip -n "$name-cli" address add 10.30.100.2/22 dev uetun
ip -n "$name-cli" -6 address add 2001:db8:cafe::2/48 dev uetun nodad
ip -n "$name-cli" route add 192.0.2.0/24 dev uetun
ip -n "$name-cli" -6 route add 2001:db8:2::/64 dev uetun
ip -n "$name-lan" route add 10.30.100.0/22 via 192.0.2.1
ip -n "$name-lan" -6 route add 2001:db8:cafe::/48 via 2001:db8:2::1
ip netns exec "$name-ue" sysctl -qw net.ipv4.ip_forward=1 net.ipv6.conf.all.forwarding=1
python3 -B -E "$test_directory/discovery-netns.py" "$name-ue" "$name-lan" "$name-cli"
NAMESPACE
