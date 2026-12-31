# User-plane architecture

EasyCore-gOpen5GS offers two UPF backends for IP PDU sessions. Both use the same PFCP control plane. Trusted LAN routing, DNN isolation, multicast and discovery continue to use the existing policy. [Trusted LAN architecture](MULTICAST.md)

| Backend | Processing model | Use |
| --- | --- | --- |
| `socket` | The owner handles PFCP, N3 and N6. Linux can batch GTP-U socket I/O. | Default for standard installs and the compatibility reference. |
| `native` | Up to 32 Linux workers process eligible established-session unicast. The owner handles PFCP and traffic outside the compiled forwarding rules. | Opt-in lab use with one GTP-U bind and one multiqueue IP TUN. |

The SGW-U has the same two backends. Its native workers relay established S1-U and S5/S8-U bearers, and the UPF's native workers also serve EPC default bearers in the PGW-U role. [Native EPC user plane](EPC-NATIVE-USERPLANE.md)

## Socket backend ownership

In socket mode, one event-loop thread runs PFCP FSM work, session timers and N3/N6 callbacks. UDP and TUN descriptors are nonblocking. Before Phase 0.7, the callbacks already drained up to 32 packets per readiness event, while each GTP-U receive, GTP-U send and TUN read or write used an individual syscall. Linux epoll is level-triggered here and can deliver another readiness event after a bounded callback. Session and rule pointers stay on the owner thread. [Linux networking scaling](https://docs.kernel.org/networking/scaling.html)

| Path | State-dependent operations |
| --- | --- |
| N3 ingress | Strip and validate the UDP-carried GTP-U header. Resolve TEID or session, inspect QFI and packet filter, and check UE source address or framed route. Forward through existing FAR and usage-accounting behavior. |
| N6 ingress | Read the TUN or TAP packet, classify multicast or look up the UE by IPv4 or IPv6 ownership, and fall back to the framed-route trie where applicable. Resolve PDR/FAR and account usage before forwarding or buffering. |
| N3 egress | Build the GTP-U header in reserved packet headroom with the selected TEID and applicable QFI. Transfer packet ownership to the send path or the existing idle FAR buffer. |
| Multicast | Match the trusted TUN/DNN, verify each recipient's current rule and address ownership, exclude the originating session, and allocate independent storage when the existing PFCP path can buffer or mutate the packet. |

URR volume and packet counts use 64-bit values. Their threshold and timing behavior remains on the forwarding path. The baseline deliberately leaves expensive per-QFI Prometheus calls disabled. Optional socket batches use aggregate event-loop counters and publish deltas once a second. The throughput report separates kernel ingress drops, socket drops, UPF validation drops and simulator receive loss. [Performance measurements](PERFORMANCE.md)

## Linux socket batching

The receive path can make one nonblocking `recvmmsg` call for up to the configured batch limit. Some or all slots can be empty when only a few datagrams are available. Talloc builds reuse unused slots in later callbacks. Fixed-pool builds return spare receive buffers at callback exit to keep them available to TUN and idle downlink buffering. A validated receive transfers that slot to the existing packet processor, which owns it until forwarding, buffering or disposal. Truncated and undersized GTP datagrams are discarded. If every receive allocation fails, the callback discards one pending datagram and gives the rest of the event loop a turn.

The transmit queue accepts only G-PDUs already approved and encapsulated by the existing PFCP path. It owns packet buffers and snapshots the send address and TEID. The queue batches consecutive packets using the same socket, flushes before returning from the callback and discards a bounded suffix under backpressure. Partial progress, interrupted calls and individual datagram errors preserve the order of the remaining attempts. The callback also flushes before immediate N3 Echo or Error Indication transmission, and before allocating a local TAP ARP or Neighbor Discovery reply. Idle FAR buffers, End Markers and PFCP transmissions retain their existing ownership and ordering. The queue never spans a PFCP event or shutdown boundary. The UDP port, encapsulation format and Linux TUN setup are unchanged. [Batch receiving](https://man7.org/linux/man-pages/man2/recvmmsg.2.html) · [Batch sending](https://man7.org/linux/man-pages/man2/sendmmsg.2.html)

Both batch sizes default to one. An explicitly requested Linux batch is bounded at 32. If the running kernel lacks one of the syscalls, the daemon logs the affected direction's fallback. Packet capacity remains bounded by the existing UPF buffer pool and `OGS_MAX_PKT_LEN`. Multicast still uses independent copies, since existing buffering can retain and mutate each GTP header. Socket batching reduces syscalls on the same forwarding path. Each datagram still traverses the kernel socket and TUN mechanisms.

## Native workers and deployment boundaries

The native backend steers N3 traffic across reuseport sockets using inner-flow headers, even when flows share the same outer UDP tunnel and TEID. It uses a fixed steering program on the multiqueue N6 TUN to keep eligible flows on a stable queue. Workers read immutable forwarding snapshots and report usage to the owner. PFCP mutations drain active user-space work before installing the new snapshot. Multicast, idle buffering, framed routes and other unsupported rule shapes use the owner path. [Native ownership and ordering](UPF-V2-ARCHITECTURE.md)

One PDU session used all 32 workers in the controlled IPv4 flow-distribution test. A physical NIC can still place the entire outer flow on one receive queue before the software selector runs. Kernel-queued packets during handover and TEID reuse, wider rule coverage, and hardware throughput remain open. Use the lab guide for activation and rollback. [Deployment](UPF-V2-DEPLOYMENT.md) · [Validation](UPF-V2-PERFORMANCE.md) · [Hardware and virtualization](HARDWARE-RECOMMENDATIONS.md)
