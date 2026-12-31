"""Configuration and packet policy for an explicitly routed trusted LAN."""

import dataclasses
import ipaddress
import json
import re
import subprocess

import yaml


IPV4 = ipaddress.IPv4Address
IPV6 = ipaddress.IPv6Address
Address = IPV4 | IPV6
Network = ipaddress.IPv4Network | ipaddress.IPv6Network
NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,62}")
INTERFACE = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,14}")
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
DNN = re.compile(r"[A-Za-z0-9][A-Za-z0-9-]*(?:\.[A-Za-z0-9][A-Za-z0-9-]*)*")
FORBIDDEN_PREFIXES = tuple(map(ipaddress.ip_network, (
    "0.0.0.0/8", "127.0.0.0/8", "169.254.0.0/16", "224.0.0.0/3",
    "::/127", "::ffff:0:0/96", "fe80::/10", "ff00::/8",
)))
DISCOVERY_SERVICES = frozenset({
    ("224.0.0.252", 5355), ("ff02::1:3", 5355),
    ("ff02::c", 1900), ("ff02::c", 3702),
})


class ConfigurationError(ValueError):
    """The scope or configured Linux integration is invalid."""


@dataclasses.dataclass(frozen=True)
class DiscoveryService:
    group: Address
    port: int


@dataclasses.dataclass(frozen=True)
class Domain:
    name: str
    dnn: str
    ue_interface: str
    lan_interface: str
    ue_prefixes: tuple[Network, ...]
    lan_prefixes: tuple[Network, ...]
    ipv4: bool
    ipv6: bool
    mdns: bool
    discovery: tuple[DiscoveryService, ...]
    discovery_rate_limit: int = 0

    def family_enabled(self, version):
        return self.ipv4 if version == 4 else self.ipv6


@dataclasses.dataclass(frozen=True)
class Firewall:
    backend: str
    forward: tuple[tuple[str, str, str], ...] = ()
    postrouting: tuple[tuple[str, str, str], ...] = ()


@dataclasses.dataclass(frozen=True)
class Site:
    enabled: bool
    domains: tuple[Domain, ...] = ()
    firewall: Firewall | None = None


def read_yaml(path):
    try:
        with open(path, encoding="utf-8") as stream:
            return yaml.safe_load(stream)
    except (OSError, yaml.YAMLError) as error:
        raise ConfigurationError(f"{path}: {error}") from error


def fields(mapping, allowed, location):
    if not isinstance(mapping, dict):
        raise ConfigurationError(f"{location} must be a mapping")
    extras = mapping.keys() - set(allowed)
    if extras:
        raise ConfigurationError(f"{location} has unknown fields: {', '.join(map(str, extras))}")
    return mapping


def switch(mapping, key, location):
    value = mapping.get(key, False)
    if type(value) is not bool:
        raise ConfigurationError(f"{location}.{key} must be true or false")
    return value


def sequence(mapping, key, location, required=False):
    value = mapping.get(key, [])
    if not isinstance(value, list) or (required and not value):
        raise ConfigurationError(f"{location}.{key} must be {'a nonempty' if required else 'a'} list")
    return value


def label(mapping, key, regex, location):
    value = mapping.get(key)
    if not isinstance(value, str) or not regex.fullmatch(value):
        raise ConfigurationError(f"{location}.{key} has an invalid name")
    return value


def prefixes(mapping, key, location):
    networks = []
    for value in sequence(mapping, key, location, required=True):
        if not isinstance(value, str) or "/" not in value:
            raise ConfigurationError(f"{location}.{key} requires explicit CIDRs")
        try:
            network = ipaddress.ip_network(value)
        except ValueError as error:
            raise ConfigurationError(f"{location}.{key}: {error}") from error
        if any(network.version == block.version and network.overlaps(block)
               for block in FORBIDDEN_PREFIXES):
            raise ConfigurationError(f"{location}.{key}: {network} is not a usable routed prefix")
        networks.append(network)
    return tuple(networks)


def discovery_services(mapping, location):
    services = []
    ports = {(4, 5353), (6, 5353)} if mapping.get("mdns") is True else set()
    for entry in sequence(mapping, "discovery", location):
        fields(entry, ("group", "udp_port"), f"{location}.discovery")
        group, port = entry.get("group"), entry.get("udp_port")
        if not isinstance(group, str) or type(port) is not int or not 1 <= port <= 65535:
            raise ConfigurationError(f"{location}.discovery needs group and udp_port")
        try:
            group = ipaddress.ip_address(group)
        except ValueError as error:
            raise ConfigurationError(f"{location}.discovery: {error}") from error
        transient = (group.version == 6 and group.scope_id is None and
                     group.packed[:2] == b"\xff\x12" and
                     0x100 <= int.from_bytes(group.packed[-4:], "big") < 0xFF000000)
        if (str(group), port) not in DISCOVERY_SERVICES and not transient:
            raise ConfigurationError(f"{location}.discovery: unsupported scoped UDP service {group}:{port}")
        binding = (group.version, port)
        if binding in ports:
            raise ConfigurationError(f"{location}.discovery: IPv{group.version} UDP port {port} is already in use")
        ports.add(binding)
        services.append(DiscoveryService(group, port))
    return tuple(services)


def parse_domains(mapping):
    domains = []
    used_interfaces = set()
    used_names = set()
    used_prefixes = []
    for index, entry in enumerate(sequence(mapping, "domains", "site", required=True)):
        location = f"domains[{index}]"
        fields(entry, ("name", "dnn", "ue_interface", "lan_interface", "ue_prefixes",
                       "lan_prefixes", "ipv4", "ipv6", "mdns", "discovery",
                       "discovery_rate_limit"), location)
        rate_limit = entry.get("discovery_rate_limit", 0)
        if type(rate_limit) is not int or not 0 <= rate_limit <= 1_000_000:
            raise ConfigurationError(f"{location}.discovery_rate_limit must be between 0 and 1000000")
        domain = Domain(
            label(entry, "name", NAME, location), label(entry, "dnn", DNN, location),
            label(entry, "ue_interface", INTERFACE, location),
            label(entry, "lan_interface", INTERFACE, location),
            prefixes(entry, "ue_prefixes", location), prefixes(entry, "lan_prefixes", location),
            switch(entry, "ipv4", location), switch(entry, "ipv6", location),
            switch(entry, "mdns", location), discovery_services(entry, location), rate_limit,
        )
        if domain.name in used_names:
            raise ConfigurationError(f"{location}: duplicate domain name {domain.name}")
        used_names.add(domain.name)
        for interface in (domain.ue_interface, domain.lan_interface):
            if interface == "lo" or interface in used_interfaces:
                raise ConfigurationError(f"{location}: unsafe or shared interface {interface}")
            used_interfaces.add(interface)
        for prefix in domain.ue_prefixes + domain.lan_prefixes:
            if any(prefix.version == prior.version and prefix.overlaps(prior) for prior in used_prefixes):
                raise ConfigurationError(f"{location}: overlapping trusted prefix {prefix}")
            used_prefixes.append(prefix)
        families = {prefix.version for prefix in domain.ue_prefixes}
        if families != {prefix.version for prefix in domain.lan_prefixes}:
            raise ConfigurationError(f"{location}: both sides need prefixes for the same address families")
        if any(domain.family_enabled(version) and version not in families for version in (4, 6)):
            raise ConfigurationError(f"{location}: multicast needs an explicit prefix on both links")
        if domain.mdns and not (domain.ipv4 or domain.ipv6):
            raise ConfigurationError(f"{location}: mDNS needs an enabled multicast family")
        if any(not domain.family_enabled(service.group.version) for service in domain.discovery):
            raise ConfigurationError(f"{location}: discovery group needs an enabled multicast family")
        domains.append(domain)
    return tuple(domains)


def parse_firewall(mapping):
    fields(mapping, ("backend", "forward", "postrouting"), "firewall")
    backend = mapping.get("backend")
    if backend == "iptables":
        if "forward" in mapping or "postrouting" in mapping:
            raise ConfigurationError("iptables uses FORWARD and POSTROUTING")
        return Firewall(backend)
    if backend != "nft":
        raise ConfigurationError("firewall.backend must be nft or iptables")
    chains_by_hook = []
    for hook in ("forward", "postrouting"):
        if hook not in mapping:
            raise ConfigurationError(f"firewall.{hook} is required (use [] for no postrouting chain)")
        chains = []
        for entry in sequence(mapping, hook, "firewall", required=hook == "forward"):
            if (not isinstance(entry, list) or len(entry) != 3 or
                any(not isinstance(part, str) or not IDENTIFIER.fullmatch(part) for part in entry) or
                entry[0] not in ("ip", "ip6", "inet")):
                raise ConfigurationError(f"firewall.{hook}: use [family, table, chain]")
            chain = tuple(entry)
            if chain in chains:
                raise ConfigurationError(f"firewall.{hook}: duplicate chain {entry}")
            chains.append(chain)
        chains_by_hook.append(tuple(chains))
    return Firewall(backend, *chains_by_hook)


def verify_upf(path, domains):
    config = read_yaml(path)
    upf = config.get("upf") if isinstance(config, dict) else None
    if not isinstance(upf, dict):
        raise ConfigurationError(f"{path} must contain a UPF mapping")
    sessions = sequence(upf, "session", "UPF")
    multicast = sequence(upf, "multicast", "UPF")
    if any(not isinstance(entry, dict) for entry in sessions + multicast):
        raise ConfigurationError(f"{path}: UPF session and multicast entries must be mappings")
    for domain in domains:
        selected = [entry for entry in sessions
                    if (entry.get("dev") or "ecgtun") == domain.ue_interface]
        if any(entry.get("dev") != domain.ue_interface or entry.get("dnn") != domain.dnn
               for entry in selected):
            raise ConfigurationError(f"{domain.name}: trusted UPF tunnel is shared or mapped implicitly")
        try:
            networks = {ipaddress.ip_network(entry["subnet"], strict=False) for entry in selected}
        except (KeyError, TypeError, ValueError) as error:
            raise ConfigurationError(f"{domain.name}: invalid UPF session subnet in {path}") from error
        if networks != set(domain.ue_prefixes) or len(selected) != len(networks):
            raise ConfigurationError(
                f"{domain.name}: UPF session dev, DNN and prefixes must exactly match this trusted domain")
        selected = [entry for entry in multicast if entry.get("dev") == domain.ue_interface]
        if not domain.ipv4 and not domain.ipv6 and not selected:
            continue
        if len(selected) != 1 or selected[0].get("dnn") != domain.dnn:
            raise ConfigurationError(f"{domain.name}: UPF needs exactly one matching multicast entry")
        entry = selected[0]
        supplied = set(discovery_services(entry, f"{path} UPF multicast"))
        different_flags = any(switch(entry, key, path) != getattr(domain, key)
                              for key in ("ipv4", "ipv6", "mdns"))
        if different_flags or supplied != set(domain.discovery):
            raise ConfigurationError(f"{domain.name}: trusted multicast flags/discovery differ from UPF")


def load_site(path, upf_path=None, check_upf=True):
    raw = fields(read_yaml(path), ("enabled", "upf_config", "domains", "firewall"), "site")
    if not switch(raw, "enabled", "site"):
        return Site(False)
    domains = parse_domains(raw)
    firewall = parse_firewall(raw.get("firewall"))
    if check_upf:
        upf_path = upf_path or raw.get("upf_config")
        if not isinstance(upf_path, str) or not upf_path:
            raise ConfigurationError("specify the UPF configuration with upf_config or --upf-config")
        verify_upf(upf_path, domains)
    return Site(True, domains, firewall)


def ip_json(*args):
    output = subprocess.check_output(["ip", "-j", *args], text=True)
    return json.loads(output)


def verify_links(domains):
    families = {prefix.version for domain in domains for prefix in domain.ue_prefixes}
    for version, key in ((4, "net/ipv4/ip_forward"), (6, "net/ipv6/conf/all/forwarding")):
        if version in families:
            with open(f"/proc/sys/{key}", encoding="ascii") as stream:
                if stream.read().strip() != "1":
                    raise ConfigurationError(f"{key.replace('/', '.')} must be enabled by the administrator")
    for domain in domains:
        for iface, kind, networks in (
            (domain.ue_interface, "tun", domain.ue_prefixes),
            (domain.lan_interface, "ether", domain.lan_prefixes),
        ):
            records = ip_json("-details", "address", "show", "dev", iface)
            if len(records) != 1 or "UP" not in records[0].get("flags", []):
                raise ConfigurationError(f"{iface}: expected exactly one administratively up link")
            record = records[0]
            link_info = record.get("linkinfo", {})
            is_tun = link_info.get("info_kind") == "tun" and link_info.get("info_data", {}).get("type") == "tun"
            if (kind == "tun" and not is_tun) or (kind == "ether" and record.get("link_type") != "ether"):
                raise ConfigurationError(f"{iface}: expected a {kind} interface")
            addresses = {ipaddress.ip_interface(f"{item['local']}/{item['prefixlen']}").network
                         for item in record.get("addr_info", [])}
            if not set(networks) <= addresses:
                raise ConfigurationError(f"{iface}: missing directly connected configured subnet(s)")
