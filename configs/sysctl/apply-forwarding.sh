#!/bin/sh
set -eu

message() {
    printf 'EasyCore-gOpen5GS: %s\n' "$*" >&2
}

same_inode() {
    left=$(stat -Lc '%d:%i' -- "$1" 2>/dev/null) || return 1
    right=$(stat -Lc '%d:%i' -- "$2" 2>/dev/null) || return 1
    [ "$left" = "$right" ]
}

if [ -n "${DESTDIR:-}" ] || [ -n "${DPKG_ROOT:-}" ] || [ "$(id -u)" != 0 ] ||
   [ "$(uname -s)" != Linux ]; then
    message 'Skipping live host configuration for a staged, non-root or non-Linux installation.'
    exit 0
fi
if [ -n "${container:-}" ] || [ -f /.dockerenv ] || [ -f /run/.containerenv ] ||
   [ -f /run/systemd/container ] || ! same_inode / /proc/1/root ||
   ! same_inode /proc/1/ns/net /proc/self/ns/net ||
   { command -v systemd-detect-virt >/dev/null 2>&1 &&
     { systemd-detect-virt --quiet --container || systemd-detect-virt --quiet --chroot; }; }; then
    message 'Skipping live host configuration in a container or chroot.'
    exit 0
fi

name=90-globex5gs-forwarding.conf

install_services() {
    generated=$1
    log_dir=$2
    if ! command -v systemd-sysusers >/dev/null 2>&1; then
        message 'systemd-sysusers is unavailable. Systemd units were generated in the build tree.'
        return
    fi

    unit_dir=
    if command -v pkg-config >/dev/null 2>&1; then
        unit_dir=$(pkg-config --variable=systemdsystemunitdir systemd 2>/dev/null || :)
    fi
    if [ -z "$unit_dir" ]; then
        unit_dir=/usr/lib/systemd/system
    fi

    printf '%s\n' 'g globex5gs -' 'u globex5gs - "EasyCore-gOpen5GS core" /nonexistent' | systemd-sysusers -
    install -d -m 0750 -o globex5gs -g globex5gs "$log_dir" "$log_dir/tls"
    (umask 022; mkdir -p "$unit_dir" /usr/lib/systemd/network)
    install -m 0644 "$generated"/globex5gs-*.service "$unit_dir/"
    install -m 0644 "$generated"/99-globex5gs.netdev "$generated"/99-globex5gs.network \
        /usr/lib/systemd/network/
    message 'Installed EasyCore-gOpen5GS units and glbxtun network definitions.'
}

case $#:${1:-} in
    0:)
        ;;
    4:--install-source)
        destination=/usr/local/lib/sysctl.d/$name
        if [ -e "$destination" ] || [ -L "$destination" ]; then
            if ! cmp -s "$2" "$destination"; then
                message "Preserving existing configuration $destination."
            fi
        else
            (umask 022; mkdir -p /usr/local/lib/sysctl.d)
            install -m 0644 "$2" "$destination"
        fi
        install_services "$3" "$4"
        ;;
    *)
        message 'Usage: apply-forwarding.sh [--install-source SETTING_FILE SYSTEMD_BUILD_DIR LOG_DIR]'
        exit 2
        ;;
esac

# Report only the two forwarding settings. Resolve same-name masks by directory
# priority before sorting by basename, and consider the procps legacy file last.
forwarding_config() {
    directories='/etc/sysctl.d /run/sysctl.d /usr/local/lib/sysctl.d /usr/lib/sysctl.d /lib/sysctl.d'
    for dir in $directories; do
        for file in "$dir"/*.conf; do
            if [ -f "$file" ] || [ -L "$file" ]; then
                printf '%s\n' "${file##*/}"
            fi
        done
    done | LC_ALL=C sort -u | while IFS= read -r basename; do
        for dir in $directories; do
            file=$dir/$basename
            if [ -e "$file" ] || [ -L "$file" ]; then
                printf '%s\n' "$file"
                break
            fi
        done
    done
    if [ -f /etc/sysctl.conf ]; then
        printf '%s\n' /etc/sysctl.conf
    fi
}

effective_settings() {
    forwarding_config | awk '
        function trim(value) {
            sub(/^[[:space:]]+/, "", value)
            sub(/[[:space:]]+$/, "", value)
            return value
        }
        BEGIN {
            keys[1] = "net.ipv4.ip_forward"
            keys[2] = "net.ipv6.conf.all.forwarding"
        }
        {
            path = $0
            while ((getline line < path) > 0) {
                sub(/[;#].*$/, "", line)
                separator = index(line, "=")
                if (!separator)
                    continue
                key = trim(substr(line, 1, separator - 1))
                sub(/^-[[:space:]]*/, "", key)
                gsub(/\//, ".", key)
                if (key == "net.ipv4.conf.all.forwarding")
                    key = keys[1]
                if (key == keys[1] || key == keys[2]) {
                    values[key] = trim(substr(line, separator + 1))
                    files[key] = path
                }
            }
            close(path)
        }
        END {
            for (i = 1; i <= 2; i++) {
                key = keys[i]
                if (key in files)
                    print key "\t" (values[key] == "" ? "empty" : values[key]) "\t" files[key]
                else
                    print key "\tmissing\t(active sysctl configuration)"
            }
        }
    '
}

if ! command -v sysctl >/dev/null 2>&1; then
    message 'Unable to apply IP forwarding immediately because sysctl is unavailable.'
    exit 1
fi

settings=$(effective_settings)
tab=$(printf '\t')
status=0
while IFS="$tab" read -r key value file; do
    if [ "$value" != 1 ]; then
        message "Forwarding override for $key ($value) in $file. Preserving the current kernel setting."
        continue
    fi
    if ! actual=$(sysctl -n "$key"); then
        message "Unable to read $key. Confirm kernel forwarding support and retry."
        status=1
        continue
    fi
    if [ "$actual" != 1 ] && ! sysctl -q -w "$key=1"; then
        message "Unable to enable $key. Check kernel and mount permissions."
        status=1
        continue
    fi
    if [ "$(sysctl -n "$key")" != 1 ]; then
        message "$key did not remain enabled. Check for a concurrent administrative override."
        status=1
        continue
    fi
    message "$key = 1 (verified; persistent configuration $file)."
done <<EOF
$settings
EOF
exit "$status"
