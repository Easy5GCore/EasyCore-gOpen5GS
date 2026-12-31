"""Link-scoped UDP discovery for the opt-in EasyCore-gOpen5GS trusted LAN relay."""

from collections import OrderedDict
from dataclasses import dataclass
from functools import cached_property
from hashlib import blake2s
from ipaddress import ip_address
import logging
import selectors
import socket
import struct
import time


MDNS_PORT = 5353
MDNS_GROUPS = (ip_address("224.0.0.251"), ip_address("ff02::fb"))
LLMNR_GROUPS = (ip_address("224.0.0.252"), ip_address("ff02::1:3"))
MAX_DATAGRAM = 9000
MAX_PENDING = 128
REPLY_WINDOW = 3.0
REFLECTION_WINDOW = 0.4

# Linux UAPI constants absent from some CPython builds.
IP_PKTINFO = getattr(socket, "IP_PKTINFO", 8)
IP_RECVTTL = getattr(socket, "IP_RECVTTL", 12)
IP_MULTICAST_ALL = getattr(socket, "IP_MULTICAST_ALL", 49)
IPV6_MULTICAST_ALL = getattr(socket, "IPV6_MULTICAST_ALL", 29)
LOG = logging.getLogger(__name__)


def _dns_name(packet, offset):
    labels = []
    end = None
    pointers = set()
    wire_length = 1
    while offset < len(packet):
        size = packet[offset]
        if size == 0:
            return tuple(labels), end if end is not None else offset + 1
        if size & 0xC0 == 0xC0 and offset + 1 < len(packet):
            target = ((size & 0x3F) << 8) | packet[offset + 1]
            if target < 12 or target >= offset or target in pointers:
                break
            pointers.add(target)
            if end is None:
                end = offset + 2
            offset = target
            continue
        if size > 63 or offset + 1 + size > len(packet):
            break
        wire_length += size + 1
        if wire_length > 255:
            break
        labels.append(packet[offset + 1:offset + 1 + size].lower())
        offset += size + 1
    raise ValueError("invalid DNS name")


@dataclass(frozen=True)
class DnsMessage:
    identifier: int
    response: bool
    questions: tuple
    unicast_questions: tuple
    answers: tuple

    @cached_property
    def answer_types(self):
        indexed = {}
        for owner, kind, record_class in self.answers:
            indexed.setdefault((owner, record_class), set()).add(kind)
            indexed.setdefault((owner, 255), set()).add(kind)
        return indexed

    def answers_query(self, query, *, legacy=False):
        if not self.response or (legacy and self.identifier != query.identifier):
            return False
        expected = query.questions if legacy else query.unicast_questions
        for name, kind, record_class in expected:
            if legacy and (name, kind, record_class) in self.questions:
                return True
            kinds = self.answer_types.get((name, record_class), ())
            if kinds and (kind == 255 or kind in kinds or 5 in kinds or 47 in kinds):
                return True
        return False


def parse_mdns(packet):
    if not 12 <= len(packet) <= MAX_DATAGRAM:
        raise ValueError("invalid DNS message length")
    identifier, flags, question_count, answer_count, authority_count, extra_count = (
        struct.unpack_from("!6H", packet)
    )
    if flags & 0x7800:
        raise ValueError("unsupported DNS opcode")
    offset = 12
    questions = []
    unicast_questions = []
    for _ in range(question_count):
        name, offset = _dns_name(packet, offset)
        if offset + 4 > len(packet):
            raise ValueError("truncated DNS question")
        kind, record_class = struct.unpack_from("!HH", packet, offset)
        offset += 4
        question = (name, kind, record_class & 0x7FFF)
        questions.append(question)
        if record_class & 0x8000:
            unicast_questions.append(question)

    answers = []
    for index in range(answer_count + authority_count + extra_count):
        name, offset = _dns_name(packet, offset)
        if offset + 10 > len(packet):
            raise ValueError("truncated DNS record")
        kind, record_class, _, length = struct.unpack_from("!HHIH", packet, offset)
        offset += 10 + length
        if offset > len(packet):
            raise ValueError("truncated DNS record data")
        if index < answer_count:
            answers.append((name, kind, record_class & 0x7FFF))
    if offset != len(packet):
        raise ValueError("extra data after DNS sections")
    return DnsMessage(identifier, bool(flags & 0x8000), tuple(questions),
                      tuple(unicast_questions), tuple(answers))


@dataclass(frozen=True)
class _Rule:
    group: object
    port: int
    mdns: bool = False

    @property
    def family(self):
        return socket.AF_INET if self.group.version == 4 else socket.AF_INET6

    def accepts_hop_limit(self, hop_limit):
        if self.mdns:
            return hop_limit == 255
        if self.group in LLMNR_GROUPS:
            # RFC 4795 permits any UDP TTL and recommends 255 for older peers.
            return hop_limit in (1, 255)
        return hop_limit == 1


@dataclass(frozen=True)
class _Link:
    name: str
    index: int
    prefixes: tuple
    allow_link_local: bool = False

    def contains(self, address):
        if address.is_unspecified or address.is_multicast or address.is_loopback:
            return False
        if address.version == 6 and address.is_link_local:
            return self.allow_link_local and any(prefix.version == 6 for prefix in self.prefixes)
        for prefix in self.prefixes:
            if address in prefix:
                if address.version == 4 and prefix.prefixlen < 31:
                    return address not in (prefix.network_address, prefix.broadcast_address)
                return True
        return False

    def address(self, address, port):
        if address.version == 4:
            return str(address), port
        scope = self.index if address.is_multicast or address.is_link_local else 0
        return str(address), port, 0, scope


def _link_socket(link, rule, port, *, listen=False):
    endpoint = socket.socket(rule.family, socket.SOCK_DGRAM)
    try:
        endpoint.setblocking(False)
        endpoint.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, link.name.encode() + b"\0")
        limit = 255 if rule.mdns else 1
        if listen:
            endpoint.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        if rule.family == socket.AF_INET:
            interface = struct.pack("=4s4sI", b"\0" * 4, b"\0" * 4, link.index)
            endpoint.setsockopt(socket.IPPROTO_IP, IP_PKTINFO, 1)
            endpoint.setsockopt(socket.IPPROTO_IP, IP_RECVTTL, 1)
            endpoint.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, interface)
            endpoint.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 0)
            endpoint.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, limit)
            endpoint.setsockopt(socket.IPPROTO_IP, socket.IP_TTL, limit)
            endpoint.bind(("0.0.0.0", port))
            if listen:
                endpoint.setsockopt(socket.IPPROTO_IP, IP_MULTICAST_ALL, 0)
                endpoint.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                                    rule.group.packed + interface[4:])
        else:
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_RECVPKTINFO, 1)
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_RECVHOPLIMIT, 1)
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_IF, link.index)
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_LOOP, 0)
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_HOPS, limit)
            endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_UNICAST_HOPS, limit)
            endpoint.bind(("::", port))
            if listen:
                endpoint.setsockopt(socket.IPPROTO_IPV6, IPV6_MULTICAST_ALL, 0)
                endpoint.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_JOIN_GROUP,
                                    rule.group.packed + struct.pack("=I", link.index))
        return endpoint
    except BaseException:
        endpoint.close()
        raise


@dataclass(frozen=True)
class _Datagram:
    source: object
    port: int
    destination: object
    payload: bytes


def _receive(endpoint, link, rule):
    payload, control, flags, source = endpoint.recvmsg(MAX_DATAGRAM, socket.CMSG_SPACE(20) + socket.CMSG_SPACE(4))
    if flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC):
        return None
    incoming = None
    destination = None
    hop_limit = None
    for level, kind, data in control:
        if level == socket.IPPROTO_IP and kind == IP_PKTINFO and len(data) >= 12:
            incoming, packed = struct.unpack_from("=I4x4s", data)
            destination = ip_address(packed)
        elif level == socket.IPPROTO_IPV6 and kind == socket.IPV6_PKTINFO and len(data) >= 20:
            packed, incoming = struct.unpack_from("=16sI", data)
            destination = ip_address(packed)
        elif ((level, kind) in ((socket.IPPROTO_IP, socket.IP_TTL),
                              (socket.IPPROTO_IPV6, socket.IPV6_HOPLIMIT)) and len(data) >= 4):
            hop_limit = struct.unpack_from("=i", data)[0]
    sender = ip_address(source[0])
    if (incoming != link.index or destination is None or not link.contains(sender)
            or not source[1] or not rule.accepts_hop_limit(hop_limit)):
        return None
    return _Datagram(sender, source[1], destination, payload)


@dataclass(frozen=True)
class _Pending:
    link: _Link
    rule: _Rule
    requester: _Datagram
    query: object
    expires: float


class DiscoveryRelay:
    def __init__(self, domain):
        self.rules = [_Rule(item.group, item.port) for item in domain.discovery]
        if domain.mdns:
            self.rules.extend(_Rule(group, MDNS_PORT, True) for group in MDNS_GROUPS)
        self.links = []
        if self.rules:
            self.links = [
                _Link(domain.ue_interface, socket.if_nametoindex(domain.ue_interface), domain.ue_prefixes),
                _Link(domain.lan_interface, socket.if_nametoindex(domain.lan_interface), domain.lan_prefixes,
                      allow_link_local=True),
            ]
        self.name = domain.name
        self.selector = None
        self.listeners = {}
        self.leases = {}
        self.pending = []
        self.reflections = OrderedDict()
        self.rate = getattr(domain, "discovery_rate_limit", 0)
        self.tokens = float(self.rate)
        self.last_send = time.monotonic()
        self.last_error = -60.0

    def register(self, selector):
        self.selector = selector
        try:
            for rule in self.rules:
                if not all(any(prefix.version == rule.group.version for prefix in link.prefixes)
                           for link in self.links):
                    continue
                for position, link in enumerate(self.links):
                    endpoint = _link_socket(link, rule, rule.port, listen=True)
                    self.listeners[endpoint] = (position, rule)
                    selector.register(endpoint, selectors.EVENT_READ, self._receive_multicast)
        except BaseException:
            self.close()
            raise

    def _close(self, endpoint):
        try:
            self.selector.unregister(endpoint)
        except KeyError:
            pass
        endpoint.close()

    def expire(self):
        now = time.monotonic()
        self.pending = [entry for entry in self.pending if entry.expires > now]
        for endpoint, entry in tuple(self.leases.items()):
            if entry.expires <= now:
                self._close(endpoint)
                del self.leases[endpoint]
        while self.reflections:
            key = next(iter(self.reflections))
            if self.reflections[key] > now:
                break
            del self.reflections[key]

    def close(self):
        for endpoint in (*self.listeners, *self.leases):
            self._close(endpoint)
        self.listeners.clear()
        self.leases.clear()
        self.pending.clear()
        self.reflections.clear()

    def _listener(self, link, rule):
        for endpoint, (position, candidate) in self.listeners.items():
            if self.links[position] == link and candidate == rule:
                return endpoint
        return None

    def _send(self, endpoint, payload, address):
        if self.rate:
            now = time.monotonic()
            self.tokens = min(self.rate,
                              self.tokens + (now - self.last_send) * self.rate)
            self.last_send = now
            if self.tokens < 1:
                return False
            self.tokens -= 1
        try:
            endpoint.sendto(payload, address)
            return True
        except OSError as exc:
            self._log_error(exc)
            return False

    def _log_error(self, error):
        now = time.monotonic()
        if now - self.last_error >= 60:
            LOG.warning("Discovery relay %s: %s", self.name, error)
            self.last_error = now

    def _receive_multicast(self, endpoint):
        position, rule = self.listeners[endpoint]
        source_link = self.links[position]
        target_link = self.links[1 - position]
        try:
            datagram = _receive(endpoint, source_link, rule)
            if datagram is None:
                return
            message = parse_mdns(datagram.payload) if rule.mdns else None
            if message is not None and message.response and datagram.port != rule.port:
                return
            if datagram.destination == rule.group:
                self._forward_multicast(source_link, target_link, rule, datagram, message)
            elif message is not None and message.response and not datagram.destination.is_multicast:
                self._forward_qu_response(source_link, rule, datagram.payload, message)
        except ValueError:
            return
        except OSError as exc:
            self._log_error(exc)

    def _forward_multicast(self, source_link, target_link, rule, datagram, message):
        target_endpoint = self._listener(target_link, rule)
        if target_endpoint is None:
            return
        now = time.monotonic()
        digest = blake2s(datagram.payload, digest_size=16).digest()
        if self.reflections.get((source_link.index, rule, digest), 0) > now:
            return
        requester = _Pending(source_link, rule, datagram, message, now + REPLY_WINDOW)
        legacy = datagram.port != rule.port
        if legacy:
            if len(self.leases) >= MAX_PENDING or (message is not None and not message.questions):
                return
            with_reply = _link_socket(target_link, rule, 0)
            self.leases[with_reply] = requester
            try:
                self.selector.register(with_reply, selectors.EVENT_READ, self._receive_legacy)
            except Exception:
                del self.leases[with_reply]
                with_reply.close()
                raise
            target_endpoint = with_reply
        if not self._send(target_endpoint, datagram.payload, target_link.address(rule.group, rule.port)):
            if legacy:
                self._close(target_endpoint)
                del self.leases[target_endpoint]
            return
        if (not legacy and message is not None and not message.response and message.unicast_questions
                and len(self.pending) < MAX_PENDING):
            self.pending.append(requester)
        key = (target_link.index, rule, digest)
        self.reflections[key] = now + REFLECTION_WINDOW
        self.reflections.move_to_end(key)
        if len(self.reflections) > 2 * MAX_PENDING:
            self.reflections.popitem(last=False)

    def _forward_qu_response(self, source_link, rule, payload, message):
        now = time.monotonic()
        replied = set()
        for entry in self.pending:
            requester = entry.requester.source, entry.requester.port
            if (entry.link == source_link or entry.rule != rule or entry.expires <= now
                    or requester in replied or not message.answers_query(entry.query)):
                continue
            endpoint = self._listener(entry.link, rule)
            if endpoint is not None:
                replied.add(requester)
                self._send(endpoint, payload, entry.link.address(*requester))

    def _receive_legacy(self, endpoint):
        entry = self.leases[endpoint]
        if entry.expires <= time.monotonic():
            return
        link = self.links[1] if entry.link == self.links[0] else self.links[0]
        try:
            datagram = _receive(endpoint, link, entry.rule)
            if (datagram is None or datagram.destination.is_multicast or datagram.port != entry.rule.port
                    or (entry.query is not None
                        and not parse_mdns(datagram.payload).answers_query(entry.query, legacy=True))):
                return
            source = self._listener(entry.link, entry.rule)
            self._send(source, datagram.payload, entry.link.address(entry.requester.source, entry.requester.port))
        except ValueError:
            return
        except OSError as exc:
            self._log_error(exc)
