# Configure UE addressing and DNS

The fresh-install IPv4 pool is `10.30.100.0/22` (`255.255.252.0`). Configure the `glbxtun` interface as `10.30.100.1/22`. The inherited IPv6 pool and gateway are `2001:db8:cafe::/48` and `2001:db8:cafe::1/48`. The IPv4 allocator reserves `10.30.100.0`, `10.30.100.1` and `10.30.103.255`, leaving 1,021 eligible addresses from `10.30.100.2` through `10.30.103.254`, subject to the configured session capacity.

Use matching `session` entries in `/etc/globex5gs/smf.yaml` and `/etc/globex5gs/upf.yaml`. The YAML `subnet` fields below hold network prefixes because a separate `gateway` is present. Host interface commands need the gateway with the prefix length. Match the configured `dev` to the provisioned interface if overriding the default.

```yaml
session:
  - subnet: 10.30.100.0/22
    gateway: 10.30.100.1
  - subnet: 2001:db8:cafe::/48
    gateway: 2001:db8:cafe::1
```

The SMF also acts as the EPC PGW-C. In the shipped topology, that process allocates addresses for both access paths and sends the selected UE address to the UPF in PFCP. The UPF uses the matching subnet to forward traffic. The EPC SGW-U forwards GTP-U between its peers. When introducing independent allocating SMFs, disjoint UE address ranges or separate routing domains prevent collisions. Custom pools, per-DNN routing, and static subscriber addresses remain normal configuration options.

Set the UE DNS resolver list under `smf.dns` in preference order. LTE and 5G SA share the SMF provisioning settings. The UE receives the appropriate PCO or ePCO response to its protocol request.

```yaml
dns:
  - 10.20.100.6
  - 10.20.100.7
```

These are IPv4 addresses and require a data-network route from the UE IPv4 pool. The default profile offers no IPv6 DNS resolver, so an IPv6-only UE may have IPv6 connectivity without DNS resolution. Add reachable, operator-supplied IPv6 DNS addresses under `smf.dns` if IPv6-only UEs need DNS. The host's resolver configuration is managed independently. Forwarding and NAT policy are described in [FORWARDING.md](FORWARDING.md). Isolated protocol-level regression coverage is described in [TESTING.md](TESTING.md).
