#!/usr/bin/env bash
set -euo pipefail

if [[ $$ -ne 1 ]]; then
    if [[ $# -lt 3 || $EUID -eq 0 ]]; then
        echo 'Run as the build user with Bash. Supply the build directory, mongod binary, log directory and optional Meson test names.' >&2
        exit 2
    fi

    runner=$(realpath -- "${BASH_SOURCE[0]}")
    test_user=$(id -un)
    build_dir=$(realpath -e -- "$1")
    mongod=$(realpath -e -- "$2")
    log_root=$(realpath -e -- "$3")
    shift 3

    if [[ $# -eq 0 ]]; then
        test_list=$(meson test -C "$build_dir" --no-rebuild --list)
        mapfile -t test_names < <(awk 'NF { print $NF }' <<< "$test_list")
    else
        test_names=("$@")
    fi

    passed=0
    failed=()
    for test_name in "${test_names[@]}"; do
        if sudo unshare --net --mount --propagation private --pid --fork --kill-child --mount-proc \
            bash "$runner" "$test_user" "$build_dir" "$mongod" "$log_root" "$test_name"; then
            ((++passed))
        else
            failed+=("$test_name")
        fi
    done

    printf '%s passed, %s failed\n' "$passed" "${#failed[@]}"
    if [[ ${#failed[@]} -gt 0 ]]; then
        printf 'Failed: %s\n' "${failed[*]}"
        exit 1
    fi
    exit 0
fi

if [[ $# -ne 5 || $EUID -ne 0 || ! $5 =~ ^[A-Za-z0-9_-]+$ ]]; then
    echo 'The privileged namespace runner requires the test user, build directory, mongod, log directory and one test name.' >&2
    exit 2
fi

if [[ $(ip -o link show | cut -d: -f2 | xargs) != lo ]]; then
    echo 'The network namespace must contain only loopback.' >&2
    exit 2
fi

test_user=$1
build_dir=$(realpath -e -- "$2")
mongod=$(realpath -e -- "$3")
log_root=$(realpath -e -- "$4")
test_name=$5

test_uid=$(id -u "$test_user")
test_gid=$(id -g "$test_user")
if [[ $test_uid -eq 0 || ! -f $build_dir/build.ninja || ! -x $mongod || ! -d $log_root ]]; then
    echo 'Expected a non-root user, configured Ninja build, executable mongod, and existing log directory.' >&2
    exit 2
fi

if [[ -x $build_dir/src/upf/globex5gs-upfd ]]; then
    tunnel=glbxtun
elif [[ -x $build_dir/src/upf/open5gs-upfd ]]; then
    tunnel=ogstun
else
    echo 'Build the UPF before running the isolated tests.' >&2
    exit 2
fi

# Read the UPF gateways from the generated default test config, including the
# subnet prefix lengths. This also supports the pinned Phase 0 checkout.
mapfile -t gateways < <(awk '
    /^upf:$/ { upf = 1; next }
    /^[^[:space:]#]/ { upf = 0 }
    upf && $2 == "subnet:" { split($3, subnet, "/") }
    upf && $1 == "gateway:" && subnet[2] != "" { print $2 "/" subnet[2] }
' "$build_dir/configs/sample.yaml")
if [[ ${#gateways[@]} -ne 2 || ${gateways[0]} == *:* || ${gateways[1]} != *:* ]]; then
    echo 'Expected an IPv4 gateway followed by an IPv6 gateway in the generated sample.yaml UPF session config.' >&2
    exit 2
fi

as_test_user() {
    runuser -u "$test_user" -- "$@"
}

umask 077
run_dir=$(as_test_user mktemp -d "$log_root/$(basename "$build_dir").tests.$test_name.XXXXXX")
printf 'Test results directory: %s\n' "$run_dir"
db_dir=$run_dir/db
as_test_user mkdir -m 700 "$db_dir"
# MongoDB 8 requires at least 500 MiB free for index builds after allocating its journals.
mount -t tmpfs -o "mode=0700,uid=$test_uid,gid=$test_gid,nosuid,nodev,noexec,size=2g" tmpfs "$db_dir"

ip link set lo up
ip tuntap add name "$tunnel" mode tun user "$test_uid"
ip addr add "${gateways[0]}" dev "$tunnel"
ip -6 addr add "${gateways[1]}" dev "$tunnel" nodad
ip link set "$tunnel" up

# Retain logs while the namespace and its scratch database disappear on exit.
as_test_user "$mongod" --bind_ip 127.0.0.1 --port 27017 --dbpath "$db_dir" \
    --nounixsocket --logpath "$run_dir/mongod.log" --fork
stop_mongo() {
    as_test_user "$mongod" --dbpath "$db_dir" --shutdown 2>&1 |
        as_test_user tee "$run_dir/mongod-shutdown.log" >/dev/null
}
trap stop_mongo EXIT

{
    time as_test_user env \
        DB_URI=mongodb://127.0.0.1:27017/globex5gs_phase0 \
        meson test -C "$build_dir" --no-rebuild --num-processes 1 --timeout-multiplier 3 \
        --logbase "$(basename "$run_dir")" "$test_name"
} 2>&1 | as_test_user tee "$run_dir/meson-output.log"
