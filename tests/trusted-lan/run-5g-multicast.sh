#!/usr/bin/env bash
set -euo pipefail

runner=$(realpath -- "$0")
if [[ $$ != 1 ]]; then
    [[ ( $# == 3 || ( $# == 4 && $4 == --benchmark ) ) && $EUID != 0 ]] || {
        echo "Use as the build user: $0 BUILD_DIR MONGOD LOG_DIR [--benchmark]" >&2
        exit 2
    }
    batch=${GLOBEX5GS_TEST_UPF_BATCH:-}
    if [[ -n $batch ]] && ! [[ $batch =~ ^([1-9]|[12][0-9]|3[0-2])$ ]]; then
        echo 'GLOBEX5GS_TEST_UPF_BATCH must be between 1 and 32.' >&2
        exit 2
    fi
    workers=${GLOBEX5GS_TEST_UPF_WORKERS:-}
    if [[ -n $workers ]] && ! [[ $workers =~ ^([1-9]|[12][0-9]|3[0-2])$ ]]; then
        echo 'GLOBEX5GS_TEST_UPF_WORKERS must be between 1 and 32.' >&2
        exit 2
    fi
    exec sudo unshare --mount --propagation private --net --pid --fork \
        --kill-child --mount-proc bash "$runner" "$(id -un)" \
        "$(realpath -e -- "$1")" "$(realpath -e -- "$2")" "$(realpath -e -- "$3")" "${4:-}" "$batch" "$workers"
fi

[[ $EUID == 0 && $# == 7 ]]
[[ $(ip -o link show | cut -d: -f2 | xargs) == lo ]]
test_user=$1
build=$2
mongod=$3
logs=$4
test_flags=(GLOBEX5GS_MULTICAST_LAB=1)
if [[ $5 == --benchmark ]]; then
    test_flags+=(GLOBEX5GS_MULTICAST_BENCH=1)
fi
test_uid=$(id -u "$test_user")
test_gid=$(id -g "$test_user")
[[ $test_uid != 0 && -x $build/tests/registration/registration && -x $mongod ]]
script_dir=$(dirname "$runner")
source_dir=$(realpath "$script_dir/../..")
as_test_user() { runuser -u "$test_user" -- "$@"; }

umask 077
lab=$(as_test_user mktemp -d "$logs/5g-multicast.XXXXXX")
printf 'Multicast test output: %s\n' "$lab"
db=$lab/db
mkdir "$db"
mount -t tmpfs -o "mode=0700,uid=$test_uid,gid=$test_gid,nosuid,nodev,noexec,size=2g" tmpfs "$db"
mount -t tmpfs -o mode=0755,size=16m tmpfs /run
mkdir -m 0750 /run/globex5gs-trusted-lan
relay_pid=
peer_pid=
n3_capture=
n6_capture=
cleanup() {
    for pid in "$relay_pid" "$peer_pid" "$n3_capture" "$n6_capture"; do
        if [[ -n $pid ]]; then
            kill "$pid" 2>/dev/null || :
            wait "$pid" 2>/dev/null || :
        fi
    done
    as_test_user "$mongod" --dbpath "$db" --shutdown >/dev/null 2>&1 || :
    for result in "$lab"/*.pcap "$lab"/n3.log "$lab"/n6.log "$lab"/peer.log "$lab"/relay.log; do
        if [[ -f $result ]]; then
            chown -h "$test_uid:$test_gid" "$result"
        fi
    done
}
trap cleanup EXIT

ip link set lo up
tun_options=()
if [[ -n $7 ]]; then
    tun_options+=(multi_queue)
fi
ip tuntap add name glbxtun mode tun user "$test_uid" "${tun_options[@]}"
ip addr add 10.30.100.1/22 dev glbxtun
ip -6 addr add 2001:db8:cafe::1/48 dev glbxtun nodad
ip link set glbxtun up multicast on
ip netns add lan
ip link add lab-lan type veth peer name peer netns lan
ip link set lab-lan up
ip addr add 192.0.2.1/24 dev lab-lan
ip -6 addr add 2001:db8:60::1/64 dev lab-lan nodad
ip -n lan link set peer up
ip -n lan addr add 192.0.2.2/24 dev peer
ip -n lan -6 addr add 2001:db8:60::2/64 dev peer nodad
ip -n lan -6 route add ff00::/8 dev peer
ip -n lan route add 10.30.100.0/22 via 192.0.2.1
ip -n lan -6 route add 2001:db8:cafe::/48 via 2001:db8:60::1
sysctl -qw net.ipv4.ip_forward=1 net.ipv6.conf.all.forwarding=1
nft add table inet multicast_lab
nft 'add chain inet multicast_lab forward { type filter hook forward priority filter; policy drop; }'

awk -v batch="$6" -v workers="$7" '
    /^upf:$/ {
        print
        if (batch != "" || workers != "")
            print "  performance:"
        if (workers != "") {
            print "    backend: native"
            print "    workers: " workers
            print "    n6_steering: kernel"
        }
        if (batch != "") {
            print "    receive_batch: " batch
            print "    transmit_batch: " batch
        }
        print "  multicast:"
        print "    - {dev: glbxtun, dnn: internet, ipv4: true, ipv6: true, mdns: true}"
        upf = 1
        next
    }
    /^[^[:space:]#]/ { upf = 0 }
    { print }
    upf && /^    - subnet:/ { print "      dev: glbxtun\n      dnn: internet" }
' "$build/configs/sample.yaml" > "$lab/core.yaml"
cat > "$lab/site.yaml" <<'YAML'
enabled: true
firewall:
  backend: nft
  forward: [[inet, multicast_lab, forward]]
  postrouting: []
domains:
  - name: test
    dnn: internet
    ue_interface: glbxtun
    lan_interface: lab-lan
    ue_prefixes: [10.30.100.0/22, '2001:db8:cafe::/48']
    lan_prefixes: [192.0.2.0/24, '2001:db8:60::/64']
    ipv4: true
    ipv6: true
    mdns: true
YAML
chown "$test_uid:$test_gid" "$lab/core.yaml"
tag='EasyCore-gOpen5GS trusted LAN active'
python3 "$source_dir/misc/trusted-lan/relay.py" "$lab/site.yaml" \
    --upf-config "$lab/core.yaml" > "$lab/relay.log" 2>&1 &
relay_pid=$!
ip netns exec lan python3 "$script_dir/peer5g.py" peer "$lab/peer-ready" > "$lab/peer.log" 2>&1 &
peer_pid=$!
for _ in {1..50}; do
    if [[ -f $lab/peer-ready ]] && grep -q "$tag" "$lab/relay.log"; then
        break
    fi
    if ! kill -0 "$relay_pid" "$peer_pid" 2>/dev/null; then
        cat "$lab/relay.log" "$lab/peer.log" >&2
        exit 1
    fi
    sleep 0.1
done
if [[ ! -f $lab/peer-ready ]] || ! grep -q "$tag" "$lab/relay.log"; then
    cat "$lab/relay.log" "$lab/peer.log" >&2
    exit 1
fi
tcpdump -i lo -U -w "$lab/n3.pcap" 'udp port 2152' > "$lab/n3.log" 2>&1 &
n3_capture=$!
tcpdump -i lab-lan -U -w "$lab/n6.pcap" 'udp port 45971 or udp port 5353' > "$lab/n6.log" 2>&1 &
n6_capture=$!
as_test_user "$mongod" --bind_ip 127.0.0.1 --port 27017 --dbpath "$db" \
    --nounixsocket --logpath "$lab/mongod.log" --fork

as_test_user env "${test_flags[@]}" \
    DB_URI=mongodb://127.0.0.1:27017/globex5gs_multicast \
    timeout 120s stdbuf -oL -eL "$build/tests/registration/registration" \
    -c "$lab/core.yaml" multi-ue-test 2>&1 | as_test_user tee "$lab/test.log"
python3 -c 'import socket
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
    sock.sendto(b"done", ("192.0.2.2", 34795))'
wait "$peer_pid"
peer_pid=
cat "$lab/peer.log"
