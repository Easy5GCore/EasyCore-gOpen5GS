"""Synthetic dual-stack transport checks run by network-test.sh."""

import ctypes
import fcntl
import ipaddress
import json
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import threading
import time


V4, V6 = 0x0800, 0x86DD
PAYLOAD = b"easycore experimental IP protocol"
APPLICATION_PAYLOAD = b"easycore trusted LAN application"
APPLICATION_PORT = 41043


def packet(source, destination, hop=13, protocol=253):
    source, destination = map(ipaddress.ip_address, (source, destination))
    if source.version == 4:
        header = struct.pack(
            "!BBHHHBBH4s4s", 0x45, 0, 20 + len(PAYLOAD), 13, 0, hop, protocol, 0,
            source.packed, destination.packed,
        )
        total = sum(struct.unpack("!10H", header))
        total = (total & 0xFFFF) + (total >> 16)
        check = ~(total + (total >> 16)) & 0xFFFF
        return header[:10] + struct.pack("!H", check) + header[12:] + PAYLOAD
    return struct.pack("!IHBB16s16s", 0x60000000, len(PAYLOAD), protocol, hop,
                       source.packed, destination.packed) + PAYLOAD


def peer_ip_socket(ethertype):
    sock = socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(ethertype))
    sock.bind(("peer0", ethertype))
    return sock


def peer_capture(expected, timeout, filtered=False):
    version = expected[0] >> 4
    ethertype = V4 if version == 4 else V6
    with peer_ip_socket(ethertype) as sock:
        if filtered:
            sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "misc/trusted-lan"))
            from relay import attach_multicast_filter

            attach_multicast_filter(sock)
        print("ready", flush=True)
        deadline = time.monotonic() + timeout
        while (remaining := deadline - time.monotonic()) > 0:
            sock.settimeout(remaining)
            try:
                data = sock.recv(65575)
            except TimeoutError:
                break
            if data[:len(expected)] == expected:
                print("received", flush=True)
                return
        print("absent", flush=True)


def peer_send(data, destination, host_mac):
    group = ipaddress.ip_address(destination)
    version = group.version
    if not group.is_multicast:
        mac = bytes.fromhex(host_mac.replace(":", ""))
    elif version == 4:
        mac = b"\x01\x00\x5e" + (int(group) & 0x7FFFFF).to_bytes(3, "big")
    else:
        mac = b"\x33\x33" + group.packed[-4:]
    ethertype = V4 if version == 4 else V6
    with peer_ip_socket(ethertype) as sock:
        sock.sendto(data, ("peer0", ethertype, 0, 0, mac))


def outbound(tun, data, expected, should_arrive=True, filtered=False):
    duration = "3" if should_arrive else "0.5"
    args = ["ip", "netns", "exec", "trusted-peer", "python3", __file__,
            "capture-filtered" if filtered else "capture", expected.hex(), duration]
    with subprocess.Popen(args, text=True, stdout=subprocess.PIPE) as child:
        assert child.stdout.readline().strip() == "ready"
        os.write(tun, data)
        output, _ = child.communicate(timeout=4)
        assert child.returncode == 0
        want = "received" if should_arrive else "absent"
        assert output.strip() == want, f"LAN capture expected {want}, got {output.strip()}"


def tun_expect(tun, expected, should_arrive=True):
    deadline = time.monotonic() + (2 if should_arrive else 0.4)
    while (remaining := deadline - time.monotonic()) > 0:
        if not select.select([tun], [], [], remaining)[0]:
            break
        data = os.read(tun, 65575)
        if data == expected:
            assert should_arrive, "unexpected packet routed into UE TUN"
            return
    assert not should_arrive, "expected packet absent on UE TUN"


def open_tun(interface):
    fd = os.open("/dev/net/tun", os.O_RDWR)
    try:
        fcntl.ioctl(fd, 0x400454CA, struct.pack("16sH", interface.encode(), 0x1001))
    except OSError:
        os.close(fd)
        raise
    return fd


def exercise(blocked=False):
    tun = open_tun("ecgtun")
    try:
        if blocked:
            ue, lan = "10.30.100.2", "192.0.2.9"
            outbound(tun, packet(ue, lan), packet(ue, lan, 12), False)
            print("Existing fixture Forward policy blocked UE-to-LAN before activation or after stop.")
            return
        mac = json.loads(subprocess.check_output(
            ["ip", "-j", "link", "show", "dev", "lab-lan"], text=True))[0]["address"]
        for ue, ue_other, lan, group in (
            ("10.30.100.2", "10.30.100.3", "192.0.2.9", "239.223.17.39"),
            ("2001:db8:cafe::2", "2001:db8:cafe::3", "2001:db8:100::9", "ff15::eabc:3243"),
        ):
            # Both L3 forwarding legs carry an arbitrary non-UDP protocol with
            # source preserved and the exact routed hop decrement.
            outbound(tun, packet(ue, lan), packet(ue, lan, 12))
            outbound(tun, packet(ue, lan), packet(ue, lan, 12), False, filtered=True)
            subprocess.run(["ip", "netns", "exec", "trusted-peer", "python3", __file__,
                            "send", packet(lan, ue).hex(), ue, mac], check=True)
            tun_expect(tun, packet(lan, ue, 12))
            os.write(tun, packet(ue, ue_other))
            tun_expect(tun, packet(ue, ue_other, 12))
            outbound(tun, packet(ue, group), packet(ue, group, 12))
            outbound(tun, packet(lan, group), packet(lan, group, 12), False)
            outbound(tun, packet(ue, group, 1), packet(ue, group, 0), False)
            outbound(tun, packet(lan, lan), packet(lan, lan, 12), False)
            subprocess.run(["ip", "netns", "exec", "trusted-peer", "python3", __file__,
                            "send", packet(lan, group).hex(), group, mac], check=True)
            tun_expect(tun, packet(lan, group, 12))
            tun_expect(tun, packet(lan, group, 12), False)
            subprocess.run(["ip", "netns", "exec", "trusted-peer", "python3", __file__,
                            "send", packet(ue, group).hex(), group, mac], check=True)
            tun_expect(tun, packet(ue, group, 12), False)
        for ue, group in (("10.30.100.2", "224.0.0.1"), ("2001:db8:cafe::2", "ff02::1")):
            outbound(tun, packet(ue, group), packet(ue, group, 12), False)
        print("Dual-stack unicast, UE-to-UE, generic multicast, hop limits and scope checks passed.")
    finally:
        os.close(tun)


def application_socket(server, address, peer, transport):
    family = socket.AF_INET6 if ipaddress.ip_address(address).version == 6 else socket.AF_INET
    tcp = transport == "TCP"
    with socket.socket(family, socket.SOCK_STREAM if tcp else socket.SOCK_DGRAM) as sock:
        sock.settimeout(4)
        sock.bind((address, APPLICATION_PORT if server else 0))
        if server:
            if tcp:
                sock.listen(1)
            print("ready", flush=True)
            if tcp:
                connection, client = sock.accept()
                with connection:
                    assert client[0] == peer
                    assert connection.recv(len(APPLICATION_PAYLOAD), socket.MSG_WAITALL) == APPLICATION_PAYLOAD
                    connection.sendall(APPLICATION_PAYLOAD)
            else:
                data, client = sock.recvfrom(2048)
                assert client[0] == peer and data == APPLICATION_PAYLOAD
                sock.sendto(data, client)
        else:
            sock.connect((peer, APPLICATION_PORT))
            sock.sendall(APPLICATION_PAYLOAD)
            flags = socket.MSG_WAITALL if tcp else 0
            assert sock.recv(len(APPLICATION_PAYLOAD), flags) == APPLICATION_PAYLOAD


def open_ue_tun():
    def switch_namespace(namespace):
        if libc.setns(namespace, 0) != 0:
            raise OSError(ctypes.get_errno(), "setns failed in isolated fixture")

    libc = ctypes.CDLL(None, use_errno=True)
    with open("/proc/self/ns/net", "rb") as previous, open("/run/netns/trusted-ue", "rb") as ue:
        switch_namespace(ue.fileno())
        try:
            return open_tun("ue0")
        finally:
            switch_namespace(previous.fileno())


def exercise_applications():
    core_tun = open_tun("ecgtun")
    ue_tun = open_ue_tun()
    stop = threading.Event()

    def relay_tun():
        # Pair the synthetic UE's network namespace with the core TUN without
        # inventing routes in either application or faking a transport handshake.
        peers = {core_tun: ue_tun, ue_tun: core_tun}
        while not stop.is_set():
            for ready in select.select(list(peers), [], [], 0.1)[0]:
                os.write(peers[ready], os.read(ready, 65575))

    worker = threading.Thread(target=relay_tun, daemon=True)
    worker.start()
    try:
        for ue, lan in (("10.30.100.2", "192.0.2.9"),
                        ("2001:db8:cafe::2", "2001:db8:100::9")):
            for transport in ("TCP", "UDP"):
                for client, server in (
                    (("trusted-peer", lan), ("trusted-ue", ue)),
                    (("trusted-ue", ue), ("trusted-peer", lan)),
                ):
                    server_args = ["ip", "netns", "exec", server[0], "python3", __file__,
                                   "server", server[1], client[1], transport]
                    with subprocess.Popen(server_args, text=True, stdout=subprocess.PIPE) as child:
                        assert child.stdout.readline().strip() == "ready"
                        subprocess.run(["ip", "netns", "exec", client[0], "python3", __file__,
                                        "client", client[1], server[1], transport], check=True, timeout=6)
                        assert child.wait(timeout=6) == 0
        print("IPv4/IPv6 bidirectional TCP and UDP application sockets preserved both source addresses.")
    finally:
        stop.set()
        worker.join()
        os.close(core_tun)
        os.close(ue_tun)


if __name__ == "__main__":
    if len(sys.argv) == 1:
        exercise()
    elif sys.argv[1] == "blocked":
        exercise(blocked=True)
    elif sys.argv[1] in ("capture", "capture-filtered"):
        peer_capture(bytes.fromhex(sys.argv[2]), float(sys.argv[3]),
                     filtered=sys.argv[1] == "capture-filtered")
    elif sys.argv[1] == "send":
        peer_send(bytes.fromhex(sys.argv[2]), sys.argv[3], sys.argv[4])
    elif sys.argv[1] == "applications":
        exercise_applications()
    else:
        application_socket(sys.argv[1] == "server", sys.argv[2], sys.argv[3], sys.argv[4])
