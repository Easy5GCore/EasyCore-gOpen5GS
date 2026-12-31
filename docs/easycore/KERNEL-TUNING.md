# Linux networking and MTU

The opt-in UPF performance settings apply socket buffering changes only to EasyCore-gOpen5GS GTP-U sockets. Host forwarding, queue, offload and firewall settings remain site-managed.

## Socket backend profiles

The compatibility profile omits `upf.performance` or selects `backend: socket` and batch sizes of one. On a Linux lab host, the following starting profile enables bounded socket batching. Compare 8, 16 and 32 against one with the same socket capacities and workload before selecting the setting for a site.

~~~yaml
upf:
  performance:
    backend: socket
    receive_batch: 16
    transmit_batch: 16
    receive_buffer: 1048576
    transmit_buffer: 1048576
~~~

Merge the block into the existing UPF map. Buffer values are requested socket bytes, with a supported configuration maximum of 16 MiB per direction and `0` to leave the system default. Linux typically reports twice the accepted value through `getsockopt`, with the request clamped by `net.core.rmem_max` or `net.core.wmem_max`. The UPF logs requested and effective values and identifies a clamp. The native backend accepts the same buffer keys for every worker socket and the control socket. A 32-worker setup applies them to 33 sockets. Size the requests for the aggregate memory budget. [Native UPF settings](UPF-V2-DEPLOYMENT.md#upf-configuration) · [Acceleration assessment](ACCELERATION.md)

If a dedicated UPF host consistently reports receive-buffer drops, measure a larger socket capacity before changing the host ceiling. Estimate the queue memory across every affected socket and preserve headroom for control-plane and host services. Document the original and proposed values. Any site-managed persistent sysctl drop-in should contain only proven changes. Remove it and restore the recorded values to reverse the tuning. EasyCore-gOpen5GS does not install a performance sysctl drop-in. [Socket buffer semantics](https://man7.org/linux/man-pages/man7/socket.7.html) · [Kernel IP sysctls](https://docs.kernel.org/networking/ip-sysctl.html)

~~~bash
sysctl net.core.rmem_max net.core.wmem_max net.core.rmem_default net.core.wmem_default
sysctl net.core.netdev_max_backlog net.core.netdev_budget net.core.netdev_budget_usecs
sysctl net.ipv4.udp_mem
ss -unmp 'sport = :2152'
nstat -az UdpRcvbufErrors UdpSndbufErrors
ip -s -details link show dev glbxtun
globex5gs-perfcheck --interface N3_IFACE --tun glbxtun
~~~

Monitor queue drops and latency before increasing backlog, interrupt moderation or NIC ring sizes. Longer queues can improve burst tolerance and also increase latency under load. Ring settings, RSS, RPS, XPS and busy poll need independent measurements on the actual NIC, driver and IRQ and CPU layout. This phase applies no connection-tracking bypass. The route/firewall owner should confirm reverse-path and conntrack behavior on each trusted interface. A host TCP congestion-control change affects host-owned sockets. It does not reconfigure TCP endpoints whose payloads pass through the UPF. [Linux packet steering](https://docs.kernel.org/networking/scaling.html)

## MTU budgeting

Find the minimum N3 IP MTU end to end. Subtract the outer IP header, the 8-byte UDP header, and the actual captured GTP-U header length including all extensions. The benchmark's G-PDU carries a 16-byte GTP-U header with a PDU Session Container. At 1,500 bytes of outer IP MTU, this allows 1,456 bytes of inner IP with outer IPv4 and 1,436 with outer IPv6, before any extra extension or tunnel. The installed 1,400-byte TUN MTU is within that budget in the simple topology. A 1,500-byte inner IP packet needs an N3 outer IP MTU of at least 1,544 for IPv4 or 1,564 for IPv6 with the same header. Nested transport encapsulation and outer IP options reduce the budget further. VLAN tags consume additional frame bytes at the link layer. [GTP-U PDU Session Container, 3GPP TS 29.281](https://www.etsi.org/deliver/etsi_ts/129200_129299/129281/18.02.00_60/ts_129281v180200p.pdf)

Check the UE-advertised MTU, the GTP-U peer path, both virtual and physical NICs, all transport VLANs and the N6 LAN. Preserve IPv4 fragmentation-needed messages and IPv6 Packet Too Big messages so endpoint PMTUD can converge. Confirm TCP MSS and test maximum-size UDP with independent captures. A jumbo N3 path alone does not qualify jumbo inner PDU support. The conventional UPF still uses a 2,048-byte allocation minus headroom for an individual packet, and this phase has not qualified jumbo inner frames. Standard path capacity is the priority for the 6 Gbps objective.
