"""Scoped rules for administrator-selected Linux firewall chains."""

import json
import shlex
import subprocess

from policy import ConfigurationError


TAG = "easycore.trusted-lan"


def interface_pairs(domain):
    return (
        (domain.ue_interface, domain.lan_interface, domain.ue_prefixes, domain.lan_prefixes),
        (domain.lan_interface, domain.ue_interface, domain.lan_prefixes, domain.ue_prefixes),
        (domain.ue_interface, domain.ue_interface, domain.ue_prefixes, domain.ue_prefixes),
    )


def rules(domains, version, nat=False):
    """Return ordered (ingress, egress, src-prefix, dst-prefix, verdict) rules."""
    result = []
    for domain in domains:
        for ingress, egress, sources, destinations in interface_pairs(domain):
            for source in sources:
                for destination in destinations:
                    if source.version == version == destination.version:
                        result.append((ingress, egress, source, destination, "return" if nat else "accept"))
            if not nat:
                result.append((ingress, egress, None, None, "drop"))
        if not nat:
            for other in domains:
                if domain == other:
                    continue
                result.extend((
                    (domain.ue_interface, other.ue_interface, None, None, "drop"),
                    (domain.ue_interface, other.lan_interface, None, None, "drop"),
                    (domain.lan_interface, other.ue_interface, None, None, "drop"),
                ))
    return result


def nft_chain(chain, hook):
    entries = json.loads(subprocess.check_output(
        ["nft", "-j", "-a", "list", "chain", *chain], text=True))["nftables"]
    chain_info = next((entry["chain"] for entry in entries if "chain" in entry), {})
    expected_type = "nat" if hook == "postrouting" else "filter"
    if chain_info.get("hook") != hook or chain_info.get("type") != expected_type:
        raise ConfigurationError(f"nft {chain}: expected a {expected_type} base chain at {hook}")
    return [entry["rule"]["handle"] for entry in entries
            if "rule" in entry and entry["rule"].get("comment") == TAG]


def nft_lines(chain, domains, nat):
    family, table, name = chain
    versions = {"inet": (4, 6), "ip": (4,), "ip6": (6,)}[family]
    result = []
    seen = set()
    for version in versions:
        for ingress, egress, src, dst, action in rules(domains, version, nat):
            expression = f'iifname "{ingress}" oifname "{egress}"'
            if src is not None:
                protocol = "ip" if version == 4 else "ip6"
                expression += f" {protocol} saddr {src} {protocol} daddr {dst}"
            elif family == "inet":
                expression += f" meta nfproto ipv{version}"
            line = f'insert rule {family} {table} {name} {expression} {action} comment "{TAG}"'
            if line not in seen:
                seen.add(line)
                result.append(line)
    return result


def iptables_binaries(domains):
    versions = {prefix.version for domain in domains for prefix in domain.ue_prefixes}
    for version, command in ((4, "iptables"), (6, "ip6tables")):
        if version in versions:
            yield version, command


def iptables_tagged(command, table, chain):
    output = subprocess.check_output([command, "-w", "-t", table, "-S", chain], text=True)
    result = []
    for line in output.splitlines():
        rule = shlex.split(line)
        if rule[:2] != ["-A", chain] or "--comment" not in rule:
            continue
        if rule[rule.index("--comment") + 1] == TAG:
            result.append(rule[2:])
    return result


class ManagedFirewall:
    def __init__(self, site):
        self.firewall = site.firewall
        self.domains = site.domains

    def change_nft(self, action):
        lines = []
        for hook, chains in (("forward", self.firewall.forward),
                             ("postrouting", self.firewall.postrouting)):
            for chain in chains:
                handles = nft_chain(chain, hook)
                if action != "check":
                    lines.extend(f'delete rule {" ".join(chain)} handle {handle}' for handle in handles)
                if action == "apply":
                    lines.extend(reversed(nft_lines(chain, self.domains, hook == "postrouting")))
        if lines:
            subprocess.run(["nft", "-f", "-"], input="\n".join(lines) + "\n", text=True, check=True)

    def change_iptables(self, action):
        for version, command in iptables_binaries(self.domains):
            for table, chain in (("filter", "FORWARD"), ("nat", "POSTROUTING")):
                tagged = iptables_tagged(command, table, chain)
                args = [command, "-w", "-t", table]
                if action != "check":
                    for rule in tagged:
                        subprocess.run([*args, "-D", chain, *rule], check=True)
                if action == "apply":
                    for ingress, egress, src, dst, verdict in reversed(rules(self.domains, version, table == "nat")):
                        rule = ["-o", egress]
                        # iptables exposes only the egress interface in POSTROUTING.
                        # Filter/FORWARD still checks both interfaces and both prefixes.
                        if table == "filter":
                            rule.extend(("-i", ingress))
                        if src is not None:
                            rule.extend(("-s", str(src), "-d", str(dst)))
                        # ACCEPT in the selected NAT chain ends processing before a later SNAT.
                        verdict = "accept" if verdict == "return" else verdict
                        rule.extend(("-m", "comment", "--comment", TAG, "-j", verdict.upper()))
                        subprocess.run([*args, "-I", chain, "1", *rule], check=True)

    def change(self, action):
        if self.firewall.backend == "nft":
            versions = {prefix.version for domain in self.domains for prefix in domain.ue_prefixes}
            covered = set()
            for family, _, _ in self.firewall.forward:
                covered.update({"inet": (4, 6), "ip": (4,), "ip6": (6,)}[family])
            if not versions <= covered:
                raise ConfigurationError("selected nft forward chains do not cover all configured IP families")
            self.change_nft(action)
        else:
            self.change_iptables(action)
