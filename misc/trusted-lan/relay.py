#!/usr/bin/env python3
"""Route scoped IP multicast between the configured UE TUN and LAN interfaces."""

import argparse
import ctypes
import errno
import fcntl
import ipaddress
import os
import selectors
import signal
import socket
import struct
import subprocess
import sys
import time

from firewall import ManagedFirewall
from policy import ConfigurationError, load_site, verify_links


ETH_P_ALL = 0x0003
ETH_P_IP = 0x0800
ETH_P_IPV6 = 0x86DD
SOL_PACKET = 263
PACKET_ADD_MEMBERSHIP = 1
PACKET_MR_ALLMULTI = 2
PACKET_STATISTICS = 6
PACKET_IGNORE_OUTGOING = 23
PACKET_OUTGOING = 4
SO_ATTACH_FILTER = 26
READ_BURST = 32
RECEIVE_BUFFER = 1024 * 1024
COUNTER_INTERVAL = 60
IPV4_LOCAL = ipaddress.IPv4Network("224.0.0.0/24")
IPV6_ROUTABLE_SCOPES = frozenset((3, 4, 5, 8, 14))
IPV6_LINK_CONTROL = frozenset((130, 131, 132, 133, 134, 135, 136, 137, 143, 151, 152, 153))
RUNTIME_DIR = "/run/globex5gs-trusted-lan"


class FilterInstruction(ctypes.Structure):
    _fields_ = [("code", ctypes.c_ushort), ("jt", ctypes.c_ubyte),
                ("jf", ctypes.c_ubyte), ("k", ctypes.c_uint32)]


class FilterProgram(ctypes.Structure):
    _fields_ = [("length", ctypes.c_ushort), ("instructions", ctypes.POINTER(FilterInstruction))]


def attach_multicast_filter(sock):
    # AF_PACKET/SOCK_DGRAM exposes an IP packet without the Ethernet header
    # on both links. Keep IPv4 224/4 and IPv6 ff00::/8 destinations in the
    # kernel receive queue. The relay checks full headers and scope in Python.
    load_byte, and_value, jump_equal, return_value = 0x30, 0x54, 0x15, 0x06
    instructions = (FilterInstruction * 12)(
        (load_byte, 0, 0, 0),            # Version nibble.
        (and_value, 0, 0, 0xF0),
        (jump_equal, 0, 4, 0x40),        # IPv4.
        (load_byte, 0, 0, 16),           # IPv4 destination.
        (and_value, 0, 0, 0xF0),
        (jump_equal, 4, 0, 0xE0),
        (return_value, 0, 0, 0),
        (jump_equal, 0, 3, 0x60),        # IPv6.
        (load_byte, 0, 0, 24),           # IPv6 destination.
        (jump_equal, 0, 1, 0xFF),
        (return_value, 0, 0, 0xFFFFFFFF),
        (return_value, 0, 0, 0),
    )
    sock.setsockopt(socket.SOL_SOCKET, SO_ATTACH_FILTER,
                    bytes(FilterProgram(len(instructions), instructions)))


def checksum(header):
    total = sum(struct.unpack(f"!{len(header) // 2}H", header))
    total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return ~total & 0xFFFF


def ipv6_upper_layer(packet, size):
    header, offset = packet[6], 40
    while header in (0, 43, 44, 51, 60):
        if offset + 2 > size:
            return None, None
        if header == 44:
            # UPF must match protocols and ports without a fragment cache.
            return None, None
        elif header == 51:
            length = (packet[offset + 1] + 2) * 4
        else:
            length = (packet[offset + 1] + 1) * 8
        header, offset = packet[offset], offset + length
        if offset > size:
            return None, None
    return header, offset


def source_in_scope(source, networks):
    return any(
        source.version == network.version and source in network and
        (source.version != 4 or network.prefixlen >= 31 or
         source not in (network.network_address, network.broadcast_address))
        for network in networks
    )


def routed_multicast(packet, domain, source_networks):
    """Return (ethertype, Ethernet group, decremented IP packet) or None."""
    if not packet:
        return None
    version = packet[0] >> 4
    if version == 4 and domain.ipv4 and len(packet) >= 20:
        header_size = (packet[0] & 0x0F) * 4
        size = struct.unpack_from("!H", packet, 2)[0]
        fragmented = struct.unpack_from("!H", packet, 6)[0] & 0x3FFF
        if (header_size < 20 or not header_size <= size <= len(packet) or fragmented or
            packet[8] < 2 or packet[9] == 2 or checksum(packet[:header_size]) != 0):
            return None
        source = ipaddress.IPv4Address(packet[12:16])
        destination = ipaddress.IPv4Address(packet[16:20])
        if not source_in_scope(source, source_networks) or not destination.is_multicast or destination in IPV4_LOCAL:
            return None
        updated = bytearray(packet[:size])
        updated[8] -= 1
        updated[10:12] = b"\0\0"
        struct.pack_into("!H", updated, 10, checksum(updated[:header_size]))
        mac = b"\x01\x00\x5e" + (int(destination) & 0x7FFFFF).to_bytes(3, "big")
        return ETH_P_IP, mac, updated
    if version == 6 and domain.ipv6 and len(packet) >= 40:
        size = 40 + struct.unpack_from("!H", packet, 4)[0]
        if size > len(packet) or packet[7] < 2:
            return None
        source = ipaddress.IPv6Address(packet[8:24])
        destination = ipaddress.IPv6Address(packet[24:40])
        if not source_in_scope(source, source_networks) or not destination.is_multicast or (packet[25] & 0x0F) not in IPV6_ROUTABLE_SCOPES:
            return None
        header, offset = ipv6_upper_layer(packet, size)
        if header is None or (header == 58 and (offset is None or offset >= size or
                                              packet[offset] in IPV6_LINK_CONTROL)):
            return None
        updated = bytearray(packet[:size])
        updated[7] -= 1
        return ETH_P_IPV6, b"\x33\x33" + destination.packed[-4:], updated
    return None


class MulticastRelay:
    def __init__(self, domain, selector):
        self.domain = domain
        self.sockets = []
        self.counters = {"received": 0, "to_lan": 0, "to_ue": 0, "policy_drop": 0,
                         "egress_drop": 0, "tun_queue_drop": 0, "lan_queue_drop": 0}
        self.queue_stats = True
        self.reported = self.counters.copy()
        try:
            self.ue = self.open_link(domain.ue_interface)
            self.lan = self.open_link(domain.lan_interface)
            # Accept multicast delivered to this Ethernet port, including groups
            # with no local IP-layer membership. The external switch controls
            # which frames are delivered to the port.
            ifindex = socket.if_nametoindex(domain.lan_interface)
            membership = struct.pack("=IHH8s", ifindex, PACKET_MR_ALLMULTI, 0, b"")
            self.lan.setsockopt(SOL_PACKET, PACKET_ADD_MEMBERSHIP, membership)
            selector.register(self.ue, selectors.EVENT_READ, self.receive)
            selector.register(self.lan, selectors.EVENT_READ, self.receive)
        except Exception:
            self.close()
            raise

    def open_link(self, interface):
        # Protocol zero keeps reception disabled until the explicit link bind.
        sock = socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, 0)
        self.sockets.append(sock)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, RECEIVE_BUFFER)
        try:
            attach_multicast_filter(sock)
        except OSError as error:
            print(f"EasyCore-gOpen5GS trusted LAN {self.domain.name}/{interface}: "
                  f"kernel multicast filter unavailable, applying packet policy in userspace ({error})",
                  file=sys.stderr, flush=True)
        try:
            sock.setsockopt(SOL_PACKET, PACKET_IGNORE_OUTGOING, 1)
        except OSError as error:
            if error.errno != errno.ENOPROTOOPT:
                raise
        sock.bind((interface, ETH_P_ALL))
        sock.setblocking(False)
        return sock

    def receive(self, inbound):
        for _ in range(READ_BURST):
            try:
                packet, address = inbound.recvfrom(65575)
            except BlockingIOError:
                break
            self.process(inbound, packet, address)

    def process(self, inbound, packet, address):
        self.counters["received"] += 1
        from_ue = inbound is self.ue
        expected_link = self.domain.ue_interface if from_ue else self.domain.lan_interface
        if (address[0] != expected_link or address[1] not in (ETH_P_IP, ETH_P_IPV6)
            or address[2] == PACKET_OUTGOING):
            self.counters["policy_drop"] += 1
            return
        source_networks = self.domain.ue_prefixes if from_ue else self.domain.lan_prefixes
        output = routed_multicast(packet, self.domain, source_networks)
        if output is None:
            self.counters["policy_drop"] += 1
            return
        ether_type, mac, data = output
        try:
            if from_ue:
                self.lan.sendto(data, (self.domain.lan_interface, ether_type, 0, 0, mac))
                self.counters["to_lan"] += 1
            else:
                self.ue.sendto(data, (self.domain.ue_interface, ether_type))
                self.counters["to_ue"] += 1
        except OSError as error:
            # Multicast is best effort. Raw link injection cannot fragment an
            # oversized packet or queue it indefinitely on a congested link.
            if error.errno not in (errno.EAGAIN, errno.ENOBUFS, errno.EMSGSIZE):
                raise
            self.counters["egress_drop"] += 1

    def report(self):
        if self.queue_stats:
            try:
                for counter, sock in zip(("tun_queue_drop", "lan_queue_drop"), self.sockets):
                    # Linux resets the packet socket statistics on each read.
                    result = sock.getsockopt(SOL_PACKET, PACKET_STATISTICS, 8)
                    self.counters[counter] += struct.unpack("=II", result)[1]
            except OSError as error:
                print(f"EasyCore-gOpen5GS trusted LAN {self.domain.name}: packet queue statistics "
                      f"unavailable ({error})", file=sys.stderr, flush=True)
                self.queue_stats = False
        if self.counters != self.reported:
            statistics = " ".join(f"{key}={value}" for key, value in self.counters.items())
            print(f"EasyCore-gOpen5GS trusted LAN {self.domain.name} multicast: {statistics}", flush=True)
            self.reported = self.counters.copy()

    def close(self):
        self.report()
        for sock in self.sockets:
            sock.close()


def hold_lock():
    os.makedirs(RUNTIME_DIR, mode=0o750, exist_ok=True)
    fd = os.open(f"{RUNTIME_DIR}/lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        os.close(fd)
        raise ConfigurationError("another trusted LAN process holds the firewall lock") from None
    return fd


def run(site, firewall):
    stopped = False

    def stop(_signal, _frame):
        nonlocal stopped
        stopped = True

    devices = []
    discovery = []
    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    try:
        with selectors.DefaultSelector() as selector:
            for domain in site.domains:
                if domain.ipv4 or domain.ipv6:
                    devices.append(MulticastRelay(domain, selector))
                if domain.mdns or domain.discovery:
                    from discovery import DiscoveryRelay

                    proxy = DiscoveryRelay(domain)
                    discovery.append(proxy)
                    proxy.register(selector)
            firewall.change("apply")
            print("EasyCore-gOpen5GS trusted LAN active: " + ", ".join(domain.name for domain in site.domains), flush=True)
            next_report = time.monotonic() + COUNTER_INTERVAL
            while not stopped:
                for key, _ in selector.select(timeout=1):
                    key.data(key.fileobj)
                for proxy in discovery:
                    proxy.expire()
                if time.monotonic() >= next_report:
                    for device in devices:
                        device.report()
                    next_report = time.monotonic() + COUNTER_INTERVAL
    finally:
        for device in devices:
            device.close()
        for proxy in discovery:
            proxy.close()
        firewall.change("cleanup")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config")
    parser.add_argument("--upf-config")
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument("--check", action="store_true", help="validate the configuration and live prerequisites")
    actions.add_argument("--cleanup", action="store_true", help="remove this config's own firewall rules")
    args = parser.parse_args()
    try:
        site = load_site(args.config, args.upf_config, check_upf=not args.cleanup)
        if not site.enabled:
            print("EasyCore-gOpen5GS trusted LAN is disabled.")
            return 0
        firewall = ManagedFirewall(site)
        if args.check:
            verify_links(site.domains)
            firewall.change("check")
            print("EasyCore-gOpen5GS trusted LAN configuration is valid.")
            return 0
        fd = hold_lock()
        try:
            if args.cleanup:
                firewall.change("cleanup")
            else:
                verify_links(site.domains)
                firewall.change("check")
                run(site, firewall)
        finally:
            os.close(fd)
        return 0
    except (OSError, ConfigurationError, subprocess.CalledProcessError) as error:
        print(f"EasyCore-gOpen5GS trusted LAN: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
