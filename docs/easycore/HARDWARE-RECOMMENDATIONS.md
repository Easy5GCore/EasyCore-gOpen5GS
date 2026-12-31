# User-plane hardware and virtualization

Use a dedicated native Linux UPF host and an independent traffic generator to qualify multi-gigabit forwarding. The development environment supports software regression and relative workload comparisons. Its virtual NIC presentation gives no physical throughput or latency measurement.

## Observed Linux development environment

`globex5gs-perfcheck --interface eth0 --inner-mtu 1400 --sample-seconds 0.2` inspected the Ubuntu 22.04.5 WSL2 guest on the Phase 0.7 workstation. The snapshot had kernel `6.18.33.2-microsoft-standard-WSL2`, an Intel Xeon Gold 6222V model string, 16 online logical CPUs and 16 cores presented by the hypervisor, one guest socket, one guest NUMA node and about 23.5 GiB of RAM. The physical CPU topology and NUMA locality were outside the guest view.

| Observation | Guest report |
| --- | --- |
| Nondedicated synthetic NIC | `hv_netvsc` on VMBus, link reported at 10,000 Mbit/s, MTU 1500 |
| Channels and queue directories | 16 combined channels, 16 RX and 16 TX directories |
| RSS | 128 Toeplitz indirection slots, eight per queue. UDP IPv4 and IPv6 hash fields include outer source and destination IPs and ports |
| Offloads | Receive and transmit checksum, GRO, GSO and receive hashing enabled. UDP-tunnel TX segmentation fixed off. UDP GRO forwarding off |
| Hardware and IRQ visibility | Physical PCI device, negotiated PCIe link and identifiable NIC IRQ distribution unavailable |
| Profiling and acceleration prerequisites | Kernel BTF and `/dev/net/tun` visible, BPF syscall and XDP sockets compiled in, kernel GTP disabled, zero reserved default huge pages. `perf`, `bpftool`, and `numactl` absent on the initial system path. `ip`, `ethtool`, and `lspci` available. Private performance tools were added for testing |

The RSS table describes policy. Actual traffic distribution depends on fields that vary in the workload and on driver parsing. Many UEs can share an identical outer IP/UDP tuple and differ only by TEID. Measure per-queue counters with representative gNB and UPF endpoints before sizing workers. A single hot core can limit forwarding while the host aggregate CPU utilization looks low. [Linux networking scaling](https://docs.kernel.org/networking/scaling.html)

The 32-worker run on 16 guest CPUs validated software queue selection and forwarding. Native inner-flow steering takes place after NIC reception. Size the physical N3 receive queues, CPU placement and worker count using measured drops and CPU load on the intended host. [Native worker results](UPF-V2-PERFORMANCE.md#32-worker-follow-up)

## Qualification tiers

Treat 5, 10, and 25 Gbit/s as test targets. Define whether the target is inner-IP goodput, outer traffic rate, or line utilization, per direction or combined, before selecting links. Size N3 and N6 independently for encapsulation, simultaneous uplink and downlink, and expected multicast replication. The theoretical packet rates below use decimal line speed, 64-byte Ethernet frames including FCS, eight bytes of preamble and start delimiter, and a 12-byte inter-frame gap. Actual rate and useful payload depend on frame sizes and protocol overhead.

| Target per direction | Minimum-frame packets/s at the stated line speed | Initial lab approach |
| --- | ---: | --- |
| 5 Gbit/s | 7.44 million | Start with 10GbE data-plane links to allow encapsulation and capacity headroom. Verify one and several outer flows at the same aggregate rate. |
| 10 Gbit/s | 14.88 million | Use 25GbE links when the requirement is 10 Gbit/s of inner-IP goodput. Include bidirectional and mixed-size runs with the actual QoS profile. |
| 25 Gbit/s | 37.20 million | Validate native Linux with 25GbE for a 25GbE line-rate study. For 25 Gbit/s inner goodput provision a higher N3 line rate or validated distribution across links. Establish packet-rate and latency limits before evaluating a different backend. |

Prefer a NIC and driver that expose per-queue statistics, RSS channels and hash fields, MSI-X affinity, negotiated PCIe characteristics and offload settings. Check negotiated PCIe speed and width, NUMA placement, CPU frequencies and scheduling during runs. Keep N3/N6 and test CPUs and memory on the NIC-local NUMA node where the platform allows it. Provision independent capacity for the generator and collector so their loss can be identified separately. Compare conventional MTU and any explicitly supported larger path MTU. Include 64-byte frames where physically possible, representative packet sizes, one-to-many flows and multicast fan-out. Record loss, pps, bits/s at both layers, p50/p95/p99 latency, saturated cores and queue drops for each direction. [Linux networking scaling](https://docs.kernel.org/networking/scaling.html)

## Virtualized alternatives

| Option | Qualification considerations |
| --- | --- |
| VMXNET3 | ESXi's paravirtualized adapter offers RSS and multiqueue with a compatible driver. Check negotiated guest queues, UDP hash spread, ring drops, ESXi CPU contention and host uplink counters. [Broadcom VMXNET3 RSS and multiqueue](https://knowledge.broadcom.com/external/article/322369/rss-and-multiqueue-support-in-linux-driv.html), [Broadcom UDP and overlay queue behavior](https://knowledge.broadcom.com/external/article/317212) |
| VirtIO | Check that guest and hypervisor negotiate the multiqueue and RSS features required by the workload. Include vhost worker placement, host bridge or switch overhead and vCPU scheduling in measurements. [OASIS VirtIO 1.3 network-device specification, §5.1](https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html) |
| SR-IOV virtual function | Evaluate a compatible NIC, IOMMU, PF/VF driver, firmware, queue allocation, offloads and administrative VLAN controls. Verify which telemetry remains available through the PF and which migration and snapshot capabilities the platform supports. [Linux PCI SR-IOV guide](https://docs.kernel.org/PCI/pci-iov-howto.html) |
| PCIe passthrough | Evaluate dedicated device ownership, IOMMU group isolation, guest NUMA locality, host interrupt and bandwidth capacity, device reset behavior and maintenance recovery. [Linux VFIO documentation](https://docs.kernel.org/driver-api/vfio.html) |

Select the platform using the same traffic matrix and forwarding state. Capture guest and host evidence together wherever the guest cannot expose physical queues, hardware timestamping, thermal limits or uplink drops. [Performance diagnostics](ACCELERATION.md#performance-diagnostics)
