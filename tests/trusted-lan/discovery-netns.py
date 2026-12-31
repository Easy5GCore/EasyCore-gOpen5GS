"""Run the discovery integration assertions from discovery-netns.sh."""

from contextlib import contextmanager
import ctypes
import fcntl
from ipaddress import ip_address, ip_network
import os
from pathlib import Path
import select
import selectors
import socket
import struct
import sys
import time
from types import SimpleNamespace

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "misc" / "trusted-lan"))
from discovery import DiscoveryRelay, MDNS_GROUPS, REPLY_WINDOW, _Link, _Rule, _dns_name, _link_socket
from test_discovery import dns_name, query, reply, resource

libc = ctypes.CDLL(None, use_errno=True)


def setns(fd):
    if libc.setns(fd, 0) != 0:
        raise OSError(ctypes.get_errno(), "setns failure")


@contextmanager
def from_namespace(name):
    previous = os.open("/proc/thread-self/ns/net", os.O_RDONLY)
    current = os.open("/run/netns/" + name, os.O_RDONLY)
    try:
        setns(current)
        yield
    finally:
        setns(previous)
        os.close(previous)
        os.close(current)


def checksum(data):
    if len(data) % 2:
        data += b"\0"
    value = sum(struct.unpack(f"!{len(data) // 2}H", data))
    while value >> 16:
        value = (value & 0xFFFF) + (value >> 16)
    return ~value & 0xFFFF


def ip_udp(src, dst, sport, dport, payload, ttl=255):
    src, dst = ip_address(src), ip_address(dst)
    body_length = 8 + len(payload)
    body = struct.pack("!HHHH", sport, dport, body_length, 0) + payload
    if src.version == 4:
        pseudo = src.packed + dst.packed + struct.pack("!BBH", 0, 17, body_length)
        header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, body_length + 20, 0, 0,
                             ttl, 17, 0, src.packed, dst.packed)
        header = header[:10] + struct.pack("!H", checksum(header)) + header[12:]
    else:
        pseudo = src.packed + dst.packed + struct.pack("!I3xB", body_length, 17)
        header = struct.pack("!IHBB16s16s", 6 << 28, body_length, 17, ttl, src.packed, dst.packed)
    return header + body[:6] + struct.pack("!H", checksum(pseudo + body) or 65535) + body[8:]


def unpack_packet(packet):
    if packet[0] >> 4 == 4 and packet[9] == 17:
        assert checksum(packet[:20]) == 0
        dst, src, ttl, data = ip_address(packet[16:20]), ip_address(packet[12:16]), packet[8], packet[20:]
        pseudo = src.packed + dst.packed + struct.pack("!BBH", 0, 17, len(data))
    elif packet[0] >> 4 == 6 and packet[6] == 17:
        dst, src, ttl, data = ip_address(packet[24:40]), ip_address(packet[8:24]), packet[7], packet[40:]
        pseudo = src.packed + dst.packed + struct.pack("!I3xB", len(data), 17)
    else:
        return None
    assert checksum(pseudo + data) == 0, "invalid UDP checksum"
    sport, dport = struct.unpack_from("!HH", data)
    return src, dst, ttl, sport, dport, data[8:]


def enter(name):
    with open("/run/netns/" + name, "rb") as ns:
        setns(ns.fileno())


def tuntap(name):
    fd = os.open("/dev/net/tun", os.O_RDWR | os.O_NONBLOCK)
    fcntl.ioctl(fd, 0x400454CA, struct.pack("16sH", name.encode(), 0x1001))
    return fd


UE_PREFIXES = (ip_network("10.30.100.0/22"), ip_network("2001:db8:cafe::/48"))
LAN_PREFIXES = (ip_network("192.0.2.0/24"), ip_network("2001:db8:2::/64"))


def verify_discovery_packets(core_namespace, lan_namespace):
    generic = _Rule(ip_address("224.0.0.252"), 5355)
    generic6 = _Rule(ip_address("ff12::fd00:1234"), 45001)
    ssdp = _Rule(ip_address("ff02::c"), 1900)
    with from_namespace(core_namespace):
        tun = tuntap("glbxtun")
        domain = SimpleNamespace(name="isolated", ue_interface="glbxtun", lan_interface="relaylan",
                                 ue_prefixes=UE_PREFIXES, lan_prefixes=LAN_PREFIXES,
                                 mdns=True, discovery=(generic, generic6, ssdp))
        relay = DiscoveryRelay(domain)
        selector = selectors.DefaultSelector()
        relay.register(selector)
    with from_namespace(lan_namespace):
        peer = _Link("peerlan", socket.if_nametoindex("peerlan"), LAN_PREFIXES, True)
        ipv4, ipv6 = [_link_socket(peer, _Rule(group, 5353, True), 5353, listen=True) for group in MDNS_GROUPS]
        app = _link_socket(peer, generic, 5355, listen=True)
        app6 = _link_socket(peer, generic6, 45001, listen=True)
        ssdp_listener = _link_socket(peer, ssdp, 1900, listen=True)
    for endpoint in (ipv4, ipv6, app, app6, ssdp_listener):
        endpoint.setblocking(False)

    def poll_for(resource, found, label):
        expiry = time.monotonic() + 1.5
        while time.monotonic() < expiry:
            for key, _ in selector.select(0.015):
                key.data(key.fileobj)
            if select.select([resource], [], [], 0.02)[0]:
                value = found(resource)
                if value is not None:
                    return value
        raise AssertionError("timeout: " + label)

    def udp_received(endpoint):
        return endpoint.recvfrom(9000)

    def tun_received(fd):
        return unpack_packet(os.read(fd, 10000))

    with from_namespace(core_namespace):
        try:
            ue_sources = ("10.30.100.2", "2001:db8:cafe::2")
            for group, ue_src, endpoint in zip(MDNS_GROUPS, ue_sources, (ipv4, ipv6)):
                name = "_g5printer._tcp.local"
                req = query(name, unicast=True)
                os.write(tun, ip_udp(ue_src, group, 5353, 5353, req))
                received, sender = poll_for(endpoint, udp_received, "TUN-to-LAN mDNS query")
                assert received == req and sender[1] == 5353
                response = reply(name)
                endpoint.sendto(response, sender)
                result = poll_for(tun, tun_received, "LAN-to-TUN QU reply")
                assert result[1:] == (ip_address(ue_src), 255, 5353, 5353, response), result
                announce = reply("_g5announce._tcp.local", ttl=120)
                endpoint.sendto(announce, peer.address(group, 5353))
                result = poll_for(tun, tun_received, "LAN-to-TUN announcement")
                assert result[1:] == (group, 255, 5353, 5353, announce), result
                goodbye = reply("_g5announce._tcp.local", ttl=0)
                endpoint.sendto(goodbye, peer.address(group, 5353))
                result = poll_for(tun, tun_received, "LAN-to-TUN goodbye")
                assert result[1:] == (group, 255, 5353, 5353, goodbye), result
                os.write(tun, ip_udp(ue_src, group, 5353, 5353, goodbye))
                for key, _ in selector.select(0.1):
                    key.data(key.fileobj)
                assert not select.select([endpoint], [], [], 0.06)[0], "reflection bounce"
                reverse_name = "_g5reverse._tcp.local"
                reverse_req = query(reverse_name, unicast=True)
                endpoint.sendto(reverse_req, peer.address(group, 5353))
                result = poll_for(tun, tun_received, "LAN-to-TUN mDNS query")
                assert result[1:] == (group, 255, 5353, 5353, reverse_req), result
                response = reply(reverse_name)
                os.write(tun, ip_udp(ue_src, result[0], 5353, 5353, response))
                received, sender = poll_for(endpoint, udp_received, "TUN-to-LAN QU reply")
                assert received == response and sender[1] == 5353

                enumeration = "_services._dns-sd._udp.local"
                req = query(enumeration)
                os.write(tun, ip_udp(ue_src, group, 5353, 5353, req))
                received, sender = poll_for(endpoint, udp_received, "multicast enumeration query")
                assert received == req and sender[1] == 5353
                response = (struct.pack("!6H", 0, 0x8400, 0, 1, 0, 0)
                            + resource(dns_name(enumeration), 12, dns_name(name)))
                endpoint.sendto(response, peer.address(group, 5353))
                result = poll_for(tun, tun_received, "multicast enumeration answer")
                assert result[1:] == (group, 255, 5353, 5353, response), result
                print(f"{group}: bidirectional QU, multicast enumeration, announcement, goodbye, "
                      "echo rejection, hop limit and checksums verified", flush=True)

            req = query("_g5mono._udp.local", identifier=922)
            os.write(tun, ip_udp("10.30.100.2", MDNS_GROUPS[0], 6002, 5353, req))
            received, sender = poll_for(ipv4, udp_received, "legacy query")
            assert received == req and sender[1] != 5353
            response = reply("_g5mono._udp.local", identifier=922, include_question=True)
            ipv4.sendto(response, sender)
            result = poll_for(tun, tun_received, "legacy reply")
            assert result[1:] == (ip_address("10.30.100.2"), 255, 5353, 6002, response), result
            time.sleep(REPLY_WINDOW + 0.05)
            relay.expire()
            assert not relay.leases
            ipv4.sendto(response, sender)
            expiry = time.monotonic() + 0.2
            while time.monotonic() < expiry:
                for key, _ in selector.select(0.02):
                    key.data(key.fileobj)
                if select.select([tun], [], [], 0.02)[0]:
                    unexpected = tun_received(tun)
                    assert unexpected is None or unexpected[-1] != response, "expired reply forwarded"
            print("Legacy mDNS source port restored and late reply rejected", flush=True)

            os.write(tun, ip_udp("10.30.100.2", generic.group, 6099, generic.port, b"query", 1))
            received, sender = poll_for(app, udp_received, "opaque discovery")
            assert received == b"query" and sender[1] != generic.port
            app.sendto(b"answer", sender)
            result = poll_for(tun, tun_received, "opaque reply")
            assert result[1:] == (ip_address("10.30.100.2"), 1, generic.port, 6099, b"answer"), result
            os.write(tun, ip_udp("10.30.100.2", MDNS_GROUPS[0], 5353, 5353, query("_g5bad._tcp.local"), 254))
            for key, _ in selector.select(0.2):
                key.data(key.fileobj)
            assert not select.select([ipv4], [], [], 0.1)[0]
            print("configured opaque discovery return and wrong-hop mDNS rejection verified")
            os.write(tun, ip_udp("2001:db8:cafe::2", generic6.group, 6002, generic6.port, b"ipv6-query", 1))
            received, sender = poll_for(app6, udp_received, "transient IPv6 discovery")
            assert received == b"ipv6-query"
            app6.sendto(b"ipv6-answer", sender)
            result = poll_for(tun, tun_received, "transient IPv6 reply")
            assert result[1:] == (ip_address("2001:db8:cafe::2"), 1, generic6.port, 6002, b"ipv6-answer"), result
            os.write(tun, ip_udp("2001:db8:cafe::2", generic6.group, 6002, generic6.port, b"wrong-hop", 2))
            for key, _ in selector.select(0.2):
                key.data(key.fileobj)
            assert not select.select([app6], [], [], 0.1)[0]
            print("transient IPv6 private-use group + UDP 45001 discovery return and hop=2 rejection verified")

            search = (b'M-SEARCH * HTTP/1.1\r\nHOST: [FF02::C]:1900\r\n'
                      b'MAN: "ssdp:discover"\r\nMX: 1\r\nST: ssdp:all\r\n\r\n')
            response = (b"HTTP/1.1 200 OK\r\nST: upnp:rootdevice\r\n"
                        b"LOCATION: http://[2001:db8:2::2]:9195/device.xml\r\n\r\n")
            os.write(tun, ip_udp("2001:db8:cafe::2", ssdp.group, 6098, ssdp.port, search, 1))
            received, sender = poll_for(ssdp_listener, udp_received, "SSDP M-SEARCH")
            assert received == search, received
            ssdp_listener.sendto(response, sender)
            result = poll_for(tun, tun_received, "SSDP unicast response")
            assert result[1:] == (ip_address("2001:db8:cafe::2"), 1, ssdp.port, 6098, response), result
            print("IPv6 SSDP M-SEARCH and unicast reply with the original LOCATION verified")
        finally:
            relay.close()
            selector.close()
            for endpoint in (ipv4, ipv6, app, app6, ssdp_listener):
                endpoint.close()
            os.close(tun)


def verify_routed_application(core_namespace, lan_namespace, ue_namespace):
    rules = tuple(_Rule(group, 5353, True) for group in MDNS_GROUPS)
    enter(core_namespace)
    corefd = tuntap("glbxtun")
    domain = SimpleNamespace(name="app", ue_interface="glbxtun", lan_interface="relaylan",
                             ue_prefixes=UE_PREFIXES, lan_prefixes=LAN_PREFIXES, mdns=True, discovery=())
    relay = DiscoveryRelay(domain)
    selector = selectors.DefaultSelector()
    relay.register(selector)

    enter(lan_namespace)
    lan = _Link("peerlan", socket.if_nametoindex("peerlan"), LAN_PREFIXES, True)
    responders = [_link_socket(lan, rule, 5353, listen=True) for rule in rules]
    tcp_servers = []
    for rule, address in zip(rules, ("192.0.2.2", "2001:db8:2::2")):
        listener = socket.socket(rule.family, socket.SOCK_STREAM)
        listener.bind((address, 9195))
        listener.listen()
        listener.setblocking(False)
        tcp_servers.append(listener)

    enter(ue_namespace)
    uefd = tuntap("uetun")
    ue = _Link("uetun", socket.if_nametoindex("uetun"), UE_PREFIXES)
    clients = [_link_socket(ue, rule, 5353, listen=True) for rule in rules]
    tcp_clients = [socket.socket(rule.family, socket.SOCK_STREAM) for rule in rules]
    enter(core_namespace)

    def pump():
        for fd, other in ((corefd, uefd), (uefd, corefd)):
            while select.select([fd], [], [], 0)[0]:
                os.write(other, os.read(fd, 15000))
        for key, _ in selector.select(0.005):
            key.data(key.fileobj)

    def receive(endpoint, callback, description):
        expiry = time.monotonic() + 4
        while time.monotonic() < expiry:
            pump()
            if select.select([endpoint], [], [], 0.005)[0]:
                return callback(endpoint)
        raise AssertionError("timed out: " + description)

    def parse_endpoints(packet, address_kind):
        _, _, _, count, _, _ = struct.unpack_from("!6H", packet)
        cursor = 12
        addresses = {}
        port = None
        target = None
        for _ in range(count):
            owner, cursor = _dns_name(packet, cursor)
            kind, _, _, size = struct.unpack_from("!HHIH", packet, cursor)
            data = cursor + 10
            if kind == 33:
                port = struct.unpack_from("!H", packet, data + 4)[0]
                target, _ = _dns_name(packet, data + 6)
            elif kind == address_kind:
                addresses[owner] = ip_address(packet[data:data+size])
            cursor = data + size
        return str(addresses[target]), port

    for rule, client, responder, service, connection, address, kind in zip(
            rules, clients, responders, tcp_servers, tcp_clients, ("192.0.2.2", "2001:db8:2::2"), (1, 28)):
        name = "_g5app._tcp.local"
        instance = "Demo." + name
        hostname = "labapp.local"
        request = query(name, unicast=True)
        if kind == 28:
            info = ip_address("2001:db8:cafe::2").packed + struct.pack("=I", ue.index)
            client.sendmsg([request], [(socket.IPPROTO_IPV6, socket.IPV6_PKTINFO, info)],
                           0, ue.address(rule.group, 5353))
        else:
            client.sendto(request, ue.address(rule.group, 5353))
        packet, sender = receive(responder, lambda sock: sock.recvfrom(9000), "service query")
        assert packet == request
        records = (
            resource(dns_name(name), 12, dns_name(instance)),
            resource(dns_name(instance), 33, struct.pack("!3H", 0, 0, 9195) + dns_name(hostname)),
            resource(dns_name(instance), 16, b"\x03k=v"),
            resource(dns_name(hostname), kind, ip_address(address).packed),
        )
        response = struct.pack("!6H", 0, 0x8400, 0, len(records), 0, 0) + b"".join(records)
        responder.sendto(response, sender)
        answer = receive(client, lambda sock: sock.recv(9000), "service answer")
        advertised = parse_endpoints(answer, kind)
        assert advertised == (address, 9195)
        connection.setblocking(False)
        connection.connect_ex(advertised)
        accepted, actual_peer = receive(service, lambda sock: sock.accept(), "discovered connection")
        assert actual_peer[0] == ("10.30.100.2" if kind == 1 else "2001:db8:cafe::2"), actual_peer
        accepted.sendall(b"EasyCore-gOpen5GS discovered service worked")
        assert receive(connection, lambda sock: sock.recv(9000), "application data") == b"EasyCore-gOpen5GS discovered service worked"
        accepted.close()
        print(f"IPv{4 if kind == 1 else 6}: {name} discovered {advertised}, TCP payload delivered from routed UE {actual_peer[0]}")
    relay.close()
    selector.close()


if __name__ == "__main__":
    core, lan, ue = sys.argv[1:]
    verify_discovery_packets(core, lan)
    verify_routed_application(core, lan, ue)
