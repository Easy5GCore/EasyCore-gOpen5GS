# Native UPF v2 architecture

Phase 0.8 adds an experimental Linux dataplane for established sessions whose PFCP rules compile into a known forwarding shape. The socket backend remains the default and the functional reference. [Backend overview](USER-PLANE-ARCHITECTURE.md) · [Lab deployment](UPF-V2-DEPLOYMENT.md)

~~~mermaid
flowchart LR
    N3["N3 GTP-U"] --> RP["Reuseport inner-flow steering"]
    RP --> W0["Worker 0, UDP and TUN queues"]
    RP --> W1["Worker 1 … N, UDP and TUN queues"]
    RP --> E["GTP-U control socket"]
    N6["N6 multiqueue TUN"] <--> W0
    N6 <--> W1
    W0 --> N3
    W1 --> N3
    W0 --> R["Per-worker exception and usage rings"]
    W1 --> R
    R --> C["PFCP and exception owner"]
    E --> C
    C --> S["Immutable forwarding table"]
    S --> W0
    S --> W1
~~~

## Inherited dependency inventory

| Dependency | Owner and use |
| --- | --- |
| PFCP FSM, transactions, PDR/FAR/QER/URR records, session pools and framed routes | Control only. Mutable lists and pooled pointers remain with the PFCP owner. Workers read compiled value records. |
| Application queue, timers, pollset, GTP node registry | Control only. Workers use independent file descriptors and readiness loops. Compiled rules copy the peer address and refer to stable startup interface/socket identities. |
| GTP-U header formats and core socket-address comparison | Reusable definitions and address comparison. The native parser selects a small supported subset. The general GTP-U decoder stays on the exception path. |
| TUN setup and I/O | The reference engine retains the inherited interface. Native Linux opens multiple descriptors on one logical IP TUN with `IFF_MULTI_QUEUE`. |
| `ogs_pkbuf`, talloc and fixed cluster pools | Control and exception forwarding. The owner converts an exception back into a legacy buffer after dequeuing its bytes. |
| Usage reporting and Prometheus | The owner retains timers, report sequences and the metrics registry. Workers publish batches of usage deltas and counter updates. |

## Ingress, egress, and packet lifetime

Linux chooses the receive socket with a bounded classic BPF reuseport program. It checks the GTP-U flags and extension lengths and combines the TEID with the inner IPv4 or IPv6 TCP/UDP tuple. Both N3 and fixed N6 steering mix the high and low bits of the hash before selecting one of up to 32 workers. This spreads flows whose ports follow power-of-two strides. Ordinary steerable flows stay on their selected socket while the socket group is unchanged. Other packets go to the control socket, including GTP-U path-management packets. BPF selects a queue. The worker still validates the packet and resolves it against installed PFCP state. Hardware outer RSS can still funnel all ingress through one IRQ or kernel receive queue. [Linux socket options](https://www.kernel.org/pub/linux/docs/man-pages/book/man-pages-6.17.pdf) · [Linux multiqueue TUN](https://docs.kernel.org/networking/tuntap.html)

Each worker owns one UDP descriptor, one TUN descriptor, fixed batch storage and two bounded SPSC rings. Idle workers block on their descriptors and a shared shutdown event. On uplink, a worker takes a `recvmmsg` batch, validates the IP source against the session, and writes the payload to its N6 queue. On downlink, it reads from its own TUN queue, resolves the destination lease, writes the GTP-U header into reserved headroom and sends with `sendmmsg`. Ordinary packets traverse neither an inter-thread packet queue nor a shared allocator. Socket and TUN reads and writes still copy across the kernel boundary.

The Linux TUN learned queue can change when reverse traffic enters another queue or when a learned entry expires. Fixed N6 steering uses a bounded `TUNSETSTEERINGEBPF` classifier to keep a supported downlink tuple on the same queue while the set of queues stays fixed. It uses a deterministic address/protocol fallback for fragments and unsupported headers. This replaces learned queue selection on the dedicated device. [Linux TUN selection](https://github.com/torvalds/linux/blob/v6.18/drivers/net/tun.c#L355-L493)

The owner handles unsupported packets and rules, idle buffering, downlink notifications, multicast, framed routes and same-subnet UE hairpin traffic. A worker copies those packets into its 128-slot exception ring. Once an exception is queued, the rest of that direction's current batch follows the same FIFO. The worker waits for its exception queue to drain before returning to direct forwarding. This preserves the order from a single input queue. Full exception rings drop the new exception. Full usage rings defer the next read batch so usage from forwarded packets cannot be lost. When the N3 send buffer is full, a worker waits up to `transmit_wait_us` for space and then sends the rest of its batch in order. Only what is still unsent after that wait is dropped, and the drop is counted. The worker keeps no queue of its own, so its receive queues bound the backlog. [Transmit backpressure](EPC-NATIVE-USERPLANE.md#transmit-backpressure)

## State publication and accounting

The compiler admits a common 5G IP session with ordinary uplink and downlink PDRs, active FARs, an open non-GBR QER, known ownership and only the recognised disjoint control rules. It also admits an EPC default bearer, which has QFI 0, an optional APN-AMBR QER and a source UE IP address on the uplink PDR. [EPC bearers](EPC-NATIVE-USERPLANE.md#upf-as-pgw-u) It copies addresses, subnets, TEIDs, QFI, peer and URR identities into indexed records. Conflicting filters, unsupported actions, missing ownership and other unproven shapes keep the session on the owner path. [PFCP PDR matching and precedence](https://www.etsi.org/deliver/etsi_ts/129200_129299/129244/18.06.00_60/ts_129244v180600p.pdf#page=30)

The owner pauses workers at the PFCP session mutation sites and when peer restoration removes sessions. Routine heartbeats and requests rejected before any rule change skip the barrier. Workers check the pause after announcing an active batch. The owner waits for active batches and drains the old exception and usage rings before changing state. It publishes the new table before sending the session response, including when a rejected modification leaves applied changes. For deletion it encodes final usage first, removes the session and publishes the table, then sends the response. This implementation rebuilds the entire table and pauses all workers for a mutation. A stalled worker can still delay an update.

The owner merges per-worker packet and byte accounting into 64-bit counters before PFCP updates or final reporting, and during periodic collection. Classified packets are counted before attempted egress, matching the reference. Each usage batch retains packet lengths, so a batch that crosses a total volume trigger can be evaluated at each packet boundary. Usage timestamps are captured at batch completion. Sessions with time-based or other unsupported reporting triggers stay on the owner path. Report latency under heavy load requires further qualification.

## Continuation checklist

- Replace the full-table barrier with finer-grained retirement. Test handover, TEID reuse and old packets already in kernel queues.
- Finish cross-queue ordering. Fragments and exceptional packets of an otherwise ordinary flow can use a different queue. Before sending the End Markers a PFCP modification requests, the owner now waits for the workers' socket transmit queues. The SGW-U also holds relayed End Markers until every worker has read past them. [GTP-U End Marker procedure](https://www.etsi.org/deliver/etsi_ts/129200_129299/129281/18.02.00_60/ts_129281v180200p.pdf#page=31)
- Enforce aggregate subscriber and QER budgets across all paths and workers. The compiled rules carry the bitrates. Ordinary N6 traffic and same-subnet hairpin delivery respect the selected PDR's gate and discard action on fallback. Shared-FAR downlink packets already buffered when a gate closes still need coverage. [3GPP TS 29.244, clauses 5.4.3 and 8.2.7](https://www.etsi.org/deliver/etsi_ts/129200_129299/129244/18.06.00_60/ts_129244v180600p.pdf#page=57)
- Move multicast replication, hairpin, framed routing and other common policy into the native dataplane. Test multiple DNNs and TUNs, advanced PDRs/QERs/URRs and idle transitions on the new architecture. EPC default bearers and the SGW-U relay are native. Dedicated EPC bearers stay with the owner. [EPC user plane](EPC-NATIVE-USERPLANE.md)
- Validate physical RSS and queue locality, NUMA placement, cgroup quota-aware selection, XDP and alternative I/O. The current worker selection uses effective CPU affinity and optional explicit pins.

Start the next iteration with the order regression in the benchmark harness. Add a held-session test that modifies and reuses PFCP tunnel state while traffic is queued, and verify that no packet reaches a reassigned subscriber. Exercise shared QER limits with one, two and four workers at the same offered rate, including a mixture of direct and exceptional traffic. Compare short volume thresholds and final usage reports, then repeat the sustained session test with an independent physical generator. The command matrix, observed regressions and deployment constraints are in the engineering record. [Measured results](UPF-V2-PERFORMANCE.md)
