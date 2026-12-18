#!/usr/bin/env bash
set -euo pipefail

launcher=$(realpath -- "$0")
if [[ $$ != 1 ]]; then
    worker_count=
    epc=
    while [[ $# -ge 1 ]]; do
        if [[ $1 == --workers && $# -ge 2 ]]; then
            worker_count=$2
            if [[ ! $worker_count =~ ^[1-9][0-9]?$ || $worker_count -gt 32 ]]; then
                echo 'Specify 1 to 32 native UPF workers.' >&2
                exit 2
            fi
            shift 2
        elif [[ $1 == --epc ]]; then
            # eNB -> SGW-U (S1-U) -> UPF as PGW-U (S5-U) -> SGi.
            epc=epc
            shift
        else
            break
        fi
    done
    if [[ $EUID == 0 || ( $# -ne 5 && $# -ne 6 ) ]]; then
        echo "Run as the build user: $0 [--workers COUNT] [--epc] BASE_BUILD ADAPTER_DIR MONGOD LOG_DIR MATRIX [UPF_BINARY]" >&2
        exit 2
    fi
    build=$(realpath -e -- "$1")
    executable=$(realpath -e -- "${6:-$build/src/upf/globex5gs-upfd}")
    sgwu_executable=
    if [[ -n ${GLOBEX5GS_PERF_SGWU:-} ]]; then
        if [[ -z $epc ]]; then
            echo 'GLOBEX5GS_PERF_SGWU requires --epc.' >&2
            exit 2
        fi
        sgwu_executable=$(realpath -e -- "$GLOBEX5GS_PERF_SGWU")
    fi
    # The second stage runs as PID 1 of new namespaces and takes every
    # setting by name.
    exec sudo unshare --mount --propagation private --net --pid --fork --kill-child --mount-proc \
        bash "$launcher" \
        user="$(id -un)" build="$build" adapter="$(realpath -e -- "$2")" \
        mongod="$(realpath -e -- "$3")" logs="$(realpath -e -- "$4")" \
        matrix="$(realpath -e -- "$5")" upf="$executable" \
        cpus="${GLOBEX5GS_PERF_CPUS:-2,4,5,6,7}" profiler="${GLOBEX5GS_PERF_PROFILER:-}" \
        rx_batch="${GLOBEX5GS_PERF_RX_BATCH:-}" tx_batch="${GLOBEX5GS_PERF_TX_BATCH:-}" \
        rx_buffer="${GLOBEX5GS_PERF_RX_BUFFER:-}" tx_buffer="${GLOBEX5GS_PERF_TX_BUFFER:-}" \
        iperf="${GLOBEX5GS_PERF_IPERF3:-}" tun_queue="${GLOBEX5GS_PERF_TUN_QUEUE:-}" \
        worker_cpus="${GLOBEX5GS_PERF_WORKER_CPUS:-}" ambr_gbps="${GLOBEX5GS_PERF_AMBR_GBPS:-}" \
        n6_steering="${GLOBEX5GS_PERF_NATIVE_STEERING:-}" workers="$worker_count" \
        epc="$epc" sgwu="$sgwu_executable" sgwu_cpu="${GLOBEX5GS_PERF_SGWU_CPU:-}" \
        sgwu_worker_cpus="${GLOBEX5GS_PERF_SGWU_WORKER_CPUS:-}"
fi

[[ $EUID == 0 ]]
[[ $(ip -o link show | cut -d: -f2 | xargs) == lo ]]
settings=" user build adapter mongod logs matrix upf cpus profiler rx_batch tx_batch
    rx_buffer tx_buffer iperf tun_queue worker_cpus ambr_gbps n6_steering workers epc
    sgwu sgwu_cpu sgwu_worker_cpus "
for name in $settings; do
    printf -v "$name" ''
done
for setting; do
    name=${setting%%=*}
    if [[ $setting != *=* || ! $settings =~ [[:space:]]"$name"[[:space:]] ]]; then
        echo "Unknown benchmark setting: $setting" >&2
        exit 2
    fi
    printf -v "$name" '%s' "${setting#*=}"
done
base_upf="$build/src/upf/globex5gs-upfd"
base_sgwu="$build/src/sgwu/globex5gs-sgwud"
sgwu=${sgwu:-$base_sgwu}
if [[ -n $epc ]]; then
    registration="$adapter/attach-perf"
    suite=simple-test
    # CPU 3 is outside the default GLOBEX5GS_PERF_CPUS.
    sgwu_cpu=${sgwu_cpu:-3}
    [[ $sgwu_cpu =~ ^(0|[1-9][0-9]*)$ ]]
else
    registration="$adapter/registration-perf"
    if [[ ! -x $registration ]]; then
        registration="$build/tests/registration/registration-perf"
    fi
    suite=multi-ue-test
    if [[ -n $sgwu_cpu$sgwu_worker_cpus ]]; then
        echo 'SGW-U settings require --epc.' >&2
        exit 2
    fi
fi
if [[ -n $sgwu_worker_cpus ]]; then
    if [[ ! $sgwu_worker_cpus =~ ^(0|[1-9][0-9]*)(,(0|[1-9][0-9]*))*$ ]]; then
        echo 'GLOBEX5GS_PERF_SGWU_WORKER_CPUS requires comma-separated CPU IDs.' >&2
        exit 2
    fi
    IFS=, read -ra sgwu_worker_list <<<"$sgwu_worker_cpus"
    sgwu_workers=${#sgwu_worker_list[@]}
    if [[ $sgwu_workers -gt 32 || $sgwu == "$base_sgwu" ]]; then
        echo 'Native SGW-U settings require at most 32 CPUs and a candidate GLOBEX5GS_PERF_SGWU.' >&2
        exit 2
    fi
fi
backend=socket
tun_flags=()
if [[ -n $worker_cpus ]]; then
    if [[ ! $worker_cpus =~ ^(0|[1-9][0-9]*)(,(0|[1-9][0-9]*))*$ ]]; then
        echo 'GLOBEX5GS_PERF_WORKER_CPUS requires comma-separated CPU IDs.' >&2
        exit 2
    fi
    IFS=, read -ra worker_list <<<"$worker_cpus"
    if [[ -n $workers && $workers -ne ${#worker_list[@]} ]]; then
        echo 'Use one forwarding CPU per configured worker.' >&2
        exit 2
    fi
    workers=${#worker_list[@]}
fi
if [[ -n $workers ]]; then
    [[ $workers =~ ^[1-9][0-9]?$ && $workers -le 32 ]]
    backend=native
    n6_steering=${n6_steering:-fixed}
    tun_flags=(multi_queue)
fi
for option in "$rx_batch" "$tx_batch" "$rx_buffer" "$tx_buffer"; do
    [[ -z $option || $option =~ ^[0-9]+$ ]]
done
if [[ -n $tun_queue ]]; then
    [[ $tun_queue =~ ^[1-9][0-9]{0,4}$ && $tun_queue -le 65535 ]]
fi
if [[ -n $ambr_gbps ]]; then
    [[ $ambr_gbps =~ ^[1-9][0-9]{0,3}$ && $ambr_gbps -le 4000 ]]
fi
if [[ -n $n6_steering ]] && [[ $backend != native || ! $n6_steering =~ ^(fixed|kernel)$ ]]; then
    echo 'GLOBEX5GS_PERF_NATIVE_STEERING requires native workers and fixed or kernel.' >&2
    exit 2
fi
if [[ -n $rx_batch$tx_batch$rx_buffer$tx_buffer$workers && $upf == "$base_upf" ]]; then
    echo 'Performance configuration overrides require an explicit candidate binary outside the reference build.' >&2
    exit 2
fi
uid=$(id -u "$user")
gid=$(id -g "$user")
[[ $uid != 0 && -x $upf && -x $sgwu && -x $mongod && -x $registration &&
   -x $adapter/n3-traffic ]]
as_user() { runuser -u "$user" -- "$@"; }
registration_user=(runuser -u "$user" --)
if [[ $n6_steering == fixed ]]; then
    # Jammy setpriv recognizes CAP_BPF by its Linux capability number.
    registration_user=(setpriv --reuid "$uid" --regid "$gid" --init-groups --reset-env \
        '--inh-caps=-all,+cap_39' '--ambient-caps=-all,+cap_39' '--bounding-set=-all,+cap_39' \
        --no-new-privs --)
fi
umask 077
lab=$(as_user mktemp -d "$logs/n3-series.XXXXXX")
printf 'N3 benchmark output: %s\n' "$lab"
db="$lab/db"
mkdir "$db"
mount -t tmpfs -o "mode=0700,uid=$uid,gid=$gid,nosuid,nodev,noexec,size=2g" tmpfs "$db"
mount -t tmpfs -o mode=0755,size=16m tmpfs /run
control=
cleanup() {
    if [[ -n $control ]]; then
        touch "$lab/done"
        wait "$control" || :
    fi
    as_user "$mongod" --dbpath "$db" --shutdown >/dev/null 2>&1 || :
    find "$lab" -maxdepth 1 -type f -exec chown -h "$uid:$gid" {} +
}
trap cleanup EXIT

ip link set lo up
ip tuntap add name glbxtun mode tun user "$uid" "${tun_flags[@]}"
ip addr add 10.30.100.1/22 dev glbxtun
ip -6 addr add 2001:db8:cafe::1/48 dev glbxtun nodad
if [[ -n $tun_queue ]]; then
    ip link set dev glbxtun txqueuelen "$tun_queue"
fi
ip link set glbxtun up
ip -details link show dev glbxtun >"$lab/tun-configuration.txt"
ip netns add perf-lan
ip link add perf-n6 type veth peer name peer netns perf-lan
ip link set perf-n6 up
ip addr add 192.0.2.1/24 dev perf-n6
ip -n perf-lan link set lo up
ip -n perf-lan link set peer up
ip -n perf-lan addr add 192.0.2.2/24 dev peer
ip -n perf-lan route add 10.30.100.0/22 via 192.0.2.1 dev peer
sysctl -qw net.ipv4.ip_forward=1
ping -qc 1 -W 1 192.0.2.2 >/dev/null

awk -v receive_batch="$rx_batch" -v transmit_batch="$tx_batch" \
    -v receive_buffer="$rx_buffer" -v transmit_buffer="$tx_buffer" \
    -v backend="$backend" -v workers="$workers" -v worker_cpus="$worker_cpus" \
    -v n6_steering="$n6_steering" -v sgwu_worker_cpus="$sgwu_worker_cpus" \
    -v sgwu_workers="${sgwu_workers:-}" '
    {
        print
        if ($0 == "sgwu:" && sgwu_worker_cpus != "") {
            print "  performance:"
            print "    backend: native"
            print "    workers: " sgwu_workers
            print "    cpu_affinity: [" sgwu_worker_cpus "]"
        }
        if ($0 == "upf:" && (receive_batch transmit_batch receive_buffer transmit_buffer workers != "")) {
            print "  performance:"
            print "    backend: " backend
            if (workers != "") {
                print "    workers: " workers
                if (worker_cpus != "") print "    cpu_affinity: [" worker_cpus "]"
                if (n6_steering != "") print "    n6_steering: " n6_steering
            }
            if (receive_batch != "") print "    receive_batch: " receive_batch
            if (transmit_batch != "") print "    transmit_batch: " transmit_batch
            if (receive_buffer != "") print "    receive_buffer: " receive_buffer
            if (transmit_buffer != "") print "    transmit_buffer: " transmit_buffer
        }
    }
' "$build/configs/sample.yaml" >"$lab/core.yaml"
chown "$uid:$gid" "$lab/core.yaml"
if [[ $upf != "$base_upf" ]]; then
    printf '#!/bin/bash\nexec %q "$@"\n' "$upf" > /run/perf-candidate-upf
    chmod 0755 /run/perf-candidate-upf
    mount --bind /run/perf-candidate-upf "$base_upf"
fi
if [[ $sgwu != "$base_sgwu" ]]; then
    printf '#!/bin/bash\nexec %q "$@"\n' "$sgwu" > /run/perf-candidate-sgwu
    chmod 0755 /run/perf-candidate-sgwu
    mount --bind /run/perf-candidate-sgwu "$base_sgwu"
fi
sha256sum "$upf" "$adapter/n3-traffic" "$registration" |
    tee "$lab/binaries.sha256"
if [[ -n $epc ]]; then
    sha256sum "$sgwu" | tee "$lab/sgwu.sha256"
fi
as_user "$mongod" --bind_ip 127.0.0.1 --port 27017 --dbpath "$db" \
    --nounixsocket --logpath "$lab/mongod.log" --fork
"${registration_user[@]}" env DB_URI=mongodb://127.0.0.1:27017/globex5gs_performance \
    GLOBEX5GS_PERF_READY="$lab/state" GLOBEX5GS_PERF_DONE="$lab/done" \
    GLOBEX5GS_PERF_AMBR_GBPS="$ambr_gbps" \
    timeout 420s stdbuf -oL -eL "$registration" \
    -c "$lab/core.yaml" "$suite" >"$lab/session.log" 2>&1 &
control=$!
for _ in {1..600}; do
    [[ ! -s $lab/state ]] || break
    kill -0 "$control" 2>/dev/null || break
    sleep 0.1
done
if [[ ! -s $lab/state ]]; then
    tail -n 70 "$lab/session.log" >&2
    exit 1
fi
if [[ -n $ambr_gbps ]] &&
        ! grep -Fq "Benchmark UE and session AMBR: $ambr_gbps Gbps in each direction" "$lab/session.log"; then
    echo 'The registration fixture did not apply the requested AMBR. Rebuild the adapter.' >&2
    exit 1
fi
pid=$(pgrep -x globex5gs-upfd)
[[ $pid =~ ^[0-9]+$ ]]
printf '%s\n' "$pid" >"$lab/upf.pid"
loaded=$(sha256sum "/proc/$pid/exe")
printf '%s\n' "$loaded" >"$lab/upf-loaded.sha256"
read -r expected _ <"$lab/binaries.sha256"
if [[ ${loaded%% *} != "$expected" ]]; then
    echo 'Running UPF binary differs from the benchmark candidate.' >&2
    exit 1
fi
if [[ -n $epc ]]; then
    sgwu_pid=$(pgrep -x globex5gs-sgwud)
    [[ $sgwu_pid =~ ^[0-9]+$ ]]
    printf '%s\n' "$sgwu_pid" >"$lab/sgwu.pid"
    loaded=$(sha256sum "/proc/$sgwu_pid/exe")
    printf '%s\n' "$loaded" >"$lab/sgwu-loaded.sha256"
    read -r expected _ <"$lab/sgwu.sha256"
    if [[ ${loaded%% *} != "$expected" ]]; then
        echo 'Running SGW-U binary differs from the benchmark candidate.' >&2
        exit 1
    fi
fi
ss -aunmp 'sport = :2152' >"$lab/upf-sockets.txt"
ip -details link show dev glbxtun >"$lab/tun-active.txt"
printf 'UPF main,gNB send,gNB receive,LAN send,LAN receive,SGW-U main\n%s,%s\n' "$cpus" "$sgwu_cpu" >"$lab/cpu-affinity.csv"
python3 "$(dirname "$launcher")/run-series.py" --traffic "$adapter/n3-traffic" \
    --matrix "$matrix" --lab "$lab" --cpus "$cpus" --profiler "$profiler" --iperf "$iperf" \
    --workers "$workers" --worker-cpus "$worker_cpus" \
    --sgwu-cpu "$sgwu_cpu" --sgwu-worker-cpus "$sgwu_worker_cpus"
touch "$lab/done"
wait "$control"
control=
