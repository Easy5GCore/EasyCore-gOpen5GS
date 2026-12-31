#!/bin/sh
set -eu

if ! ip link show dev ecgtun >/dev/null 2>&1; then
    if [ "$#" -gt 0 ]; then
        ip tuntap add name ecgtun mode tun user "$1"
    else
        ip tuntap add name ecgtun mode tun
    fi
fi
ip address replace 10.30.100.1/22 dev ecgtun
ip address replace 2001:db8:cafe::1/48 dev ecgtun
ip link set ecgtun up
