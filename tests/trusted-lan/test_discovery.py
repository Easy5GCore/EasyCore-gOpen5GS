"""Focused tests for mDNS reply correlation and trusted receive scope."""

from ipaddress import ip_address, ip_network
from pathlib import Path
import struct
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "misc" / "trusted-lan"))
from discovery import DiscoveryRelay, _Datagram, _Link, _Rule, parse_mdns


def dns_name(name):
    return b"".join(bytes((len(part),)) + part for part in name.encode().split(b".")) + b"\0"


def question(name, kind=12, *, unicast=False):
    return dns_name(name) + struct.pack("!HH", kind, 0x8001 if unicast else 1)


def resource(name, kind, value, ttl=120, cache_flush=False):
    return name + struct.pack("!HHIH", kind, 0x8001 if cache_flush else 1, ttl, len(value)) + value


def query(name, *, identifier=0, kind=12, unicast=False):
    return struct.pack("!6H", identifier, 0, 1, 0, 0, 0) + question(name, kind, unicast=unicast)


def reply(name, *, identifier=0, ttl=120, kind=12, include_question=False):
    request = question(name, kind) if include_question else b""
    owner = b"\xc0\x0c" if include_question else dns_name(name)
    return (struct.pack("!6H", identifier, 0x8400, include_question, 1, 0, 0) + request
            + resource(owner, kind, dns_name("printer." + name), ttl=ttl))


class DiscoveryTests(unittest.TestCase):
    def test_qu_response_matches_arbitrary_service(self):
        outgoing = parse_mdns(query("_Grafana-Example._tcp.local", unicast=True))
        incoming = parse_mdns(reply("_grafana-example._tcp.local"))
        self.assertTrue(incoming.answers_query(outgoing))
        self.assertFalse(parse_mdns(reply("_unrelated._tcp.local")).answers_query(outgoing))
        self.assertFalse(parse_mdns(reply("_grafana-example._tcp.local", kind=1)).answers_query(outgoing))
        self.assertFalse(incoming.answers_query(parse_mdns(query("_grafana-example._tcp.local"))))

    def test_legacy_transaction_and_compressed_owner(self):
        outgoing = parse_mdns(query("_sensors._udp.local", identifier=975))
        matching = parse_mdns(reply("_sensors._udp.local", identifier=975, include_question=True))
        mismatch = parse_mdns(reply("_sensors._udp.local", identifier=976, include_question=True))
        self.assertTrue(matching.answers_query(outgoing, legacy=True))
        self.assertFalse(mismatch.answers_query(outgoing, legacy=True))
        self.assertFalse(parse_mdns(query("_sensors._udp.local", identifier=975)).answers_query(
            outgoing, legacy=True))

    def test_announcements_and_goodbyes_keep_common_dns_sd_records(self):
        service = "_g5test._tcp.local"
        instance = "Example." + service
        host = "example.local"
        records = (
            resource(dns_name(service), 12, dns_name(instance), ttl=0),
            resource(dns_name(instance), 33, struct.pack("!3H", 0, 0, 8080) + dns_name(host), ttl=0),
            resource(dns_name(instance), 16, b"\x03k=v", ttl=0),
            resource(dns_name(host), 1, ip_address("192.0.2.10").packed, ttl=0, cache_flush=True),
            resource(dns_name(host), 28, ip_address("2001:db8::10").packed, ttl=0, cache_flush=True),
        )
        packet = struct.pack("!6H", 0, 0x8400, 0, len(records), 0, 0) + b"".join(records)
        received = parse_mdns(packet)
        self.assertTrue(received.response)
        self.assertEqual(tuple(answer[1] for answer in received.answers), (12, 33, 16, 1, 28))
        self.assertTrue(all(answer[2] == 1 for answer in received.answers))

    def test_reject_malformed_sections_or_name_pointers(self):
        good = query("_sensors._udp.local")
        for packet in (good[:-1], good + b"\0", good[:12] + b"\xc0\x0c\x00\x0c\x00\x01",
                       struct.pack("!6H", 0, 0x1000, 0, 0, 0, 0), reply("_sensors._udp.local")[:-1]):
            with self.subTest(packet=packet), self.assertRaises(ValueError):
                parse_mdns(packet)

    def test_scope_rejects_foreign_addresses_and_limits_ipv6_link_local(self):
        prefixes = (ip_network("192.0.2.0/24"), ip_network("2001:db8::/64"))
        ue = _Link("ecgtun", 10, prefixes)
        lan = _Link("trusted0", 20, prefixes, allow_link_local=True)
        for address in ("192.0.2.254", "2001:db8::10"):
            self.assertTrue(ue.contains(ip_address(address)))
        for address in ("0.0.0.0", "127.0.0.1", "192.0.2.0", "192.0.2.255", "198.51.100.1",
                        "224.0.0.251", "2001:db8:1::10", "ff02::fb", "fe80::10"):
            self.assertFalse(ue.contains(ip_address(address)))
        self.assertTrue(lan.contains(ip_address("fe80::10")))
        self.assertEqual(lan.address(ip_address("fe80::10"), 5353), ("fe80::10", 5353, 0, 20))

    def test_hop_limits_match_each_discovery_scope(self):
        for group, port, mdns, accepted in (
            ("224.0.0.251", 5353, True, (255,)),
            ("ff02::fb", 5353, True, (255,)),
            ("224.0.0.252", 5355, False, (1, 255)),
            ("ff12::fd00:1234", 45001, False, (1,)),
        ):
            rule = _Rule(ip_address(group), port, mdns)
            with self.subTest(group=group):
                self.assertEqual(tuple(hop for hop in (1, 2, 254, 255) if rule.accepts_hop_limit(hop)),
                                 accepted)

    def test_failed_query_send_does_not_authorize_unicast_reply(self):
        relay = DiscoveryRelay(SimpleNamespace(discovery=(), mdns=False, name="unit"))
        source = _Link("ecgtun", 10, (ip_network("10.30.100.0/22"),))
        peer = _Link("trusted0", 20, (ip_network("192.0.2.0/24"),))
        rule = _Rule(ip_address("224.0.0.251"), 5353, True)
        packet = query("_g5test._tcp.local", unicast=True)
        datagram = _Datagram(ip_address("10.30.100.2"), 5353, rule.group, packet)
        with patch.object(relay, "_listener", return_value=object()), patch.object(relay, "_send", return_value=False):
            relay._forward_multicast(source, peer, rule, datagram, parse_mdns(packet))
        self.assertFalse(relay.pending)
        self.assertFalse(relay.reflections)


if __name__ == "__main__":
    unittest.main()
