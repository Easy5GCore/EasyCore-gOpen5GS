# User-plane benchmarking

## Topology and units

The native Linux harness holds one real UE registration and one IPv4-capable PDU session using the repository's existing NAS and NGAP fixture. The AMF, SMF and N4 link provision the actual UPF. The fixture reports the installed N3 endpoint, uplink and downlink TEIDs, QFI and UE address. A native C generator uses those values for GTP-U traffic. The LAN endpoint is across a veth link in a second private namespace. Session setup runs before the timed traffic barrier, and teardown completes afterward. The same fixture and binary generator drive both UPF builds, changing only the selected UPF executable and its requested configuration.

- **Uplink.** The gNB generator emits valid inner IPv4 UDP in GTP-U. The LAN receiver records packets from the routed UE IP.
- **Downlink.** The LAN generator emits UDP to the assigned UE. The native gNB decodes the resulting GTP-U header and checks the receiving TEID, packet sequence and flow.
- **Duplex.** Both pairs run simultaneously. Add the two delivered inner-IP rates only if reporting combined duplex traffic. A packet entering N3 and leaving N6 counts once.

The test drives one or multiple independent inner UDP flows using one outer N3 association and one PDU session. It does not emulate radio scheduling, UE bitrate enforcement, NIC tunnel RSS or physical line rate. IPv4 application payload excludes the 20-byte inner IPv4 and 8-byte UDP headers. At 1,400 inner bytes and 16 bytes of GTP-U, one packet uses 1,416 bytes of GTP-U payload, 1,424 bytes in outer UDP, and 1,444 bytes in outer IPv4. Accounting for the Ethernet header, FCS, preamble and interframe gap gives 1,482 bytes on a representative untagged Ethernet link. Add VLAN and transport overhead for the deployed N3 path. No Ethernet wire rate is measured by loopback. [MTU budgeting](KERNEL-TUNING.md)

## Prepare and run

Use separate native Linux source and build trees for the reference and candidate, with identical release flags and distinct install prefixes. Record the exact commits, any source overlay digests and both executable hashes. The historical Phase 0.7 comparison used commit `7f36a522e9443b76f299ac90c1a0e34c5b640c2c` plus a reviewed 47-file Phase 0.6 snapshot as its reference. The Phase 0.8 comparison records the frozen socket executable separately. [Phase 0.7 reference](PERFORMANCE.md) · [Phase 0.8 reference](UPF-V2-PERFORMANCE.md#starting-point)

~~~bash
meson setup "$BUILD" "$SOURCE" --buildtype=release --wrap-mode=nodownload \
  -Dinstall_host_configuration=false --prefix="$INSTALL"
ninja -C "$BUILD"
python3 tests/performance/prepare.py "$BASE_BUILD" "$ADAPTER"
bash tests/performance/run-n3-bench.sh "$BASE_BUILD" "$ADAPTER" \
  "$MONGOD" "$LOGS" tests/performance/matrix.csv
GLOBEX5GS_PERF_RX_BATCH=16 GLOBEX5GS_PERF_TX_BATCH=16 \
  bash tests/performance/run-n3-bench.sh "$BASE_BUILD" "$ADAPTER" \
  "$MONGOD" "$LOGS" tests/performance/compare.csv "$CANDIDATE_UPF"
~~~

The `MONGOD` argument is the private MongoDB 8.0.38 binary used by the earlier tests. `LOGS` must exist. Use a stable native-filesystem copy of the test scripts for active runs. The runner enters fresh PID, network and mount namespaces, uses a tmpfs for subscriber state, and starts with loopback as the only existing interface. Endpoint and UPF affinity defaults to CPU IDs `2,4,5,6,7`. Override `GLOBEX5GS_PERF_CPUS` with five distinct allowed CPUs if needed. Reserve physical cores for the endpoints and place compiler workloads outside the measured cores when comparing runs. Pinning reduces migration within the guest. It does not reserve the host's physical cores.

Compare the candidate at `1/1`, at an explicit batch size with the same buffer settings, and then with socket capacity changed as a separate experiment. `GLOBEX5GS_PERF_RX_BUFFER` and `GLOBEX5GS_PERF_TX_BUFFER` are requests in bytes. The runner records the actual socket buffers and binary SHA-256 digests. The matrix `packet-sizes.csv` covers 64, 128, 256, 512, 1,024 and 1,400 inner bytes. `target-ramp.csv` requests 1, 2, 4, 5, 6, 8 and 10 Gbps in each direction. Report the actual sender rate and receiver goodput for each row. `soak.csv` exercises a 60-second duplex case.

Use `tcp.csv` for one- and four-stream TCP runs. Set `GLOBEX5GS_PERF_IPERF3` to the absolute iperf3 path when the package is outside the standard search path. TCP uses a separate UE-side TUN adapter whose CPU and drops are recorded. To compare queue sizes explicitly, set `GLOBEX5GS_PERF_TUN_QUEUE` to the desired number of packets. That setting affects only the disposable test TUN.

Exercise multicast on the batched UPF independently. This test establishes three sessions, measures IPv4 copy counts as subscribers are released, and checks IPv4 and IPv6 packet paths. Keep the captures in the private log directory.

~~~bash
GLOBEX5GS_TEST_UPF_BATCH=16 bash tests/trusted-lan/run-5g-multicast.sh \
  "$BUILD" "$MONGOD" "$LOGS" --benchmark
~~~

## Native worker validation

Use the worker scaling fixtures for pinned native runs. To check the 32-worker limit, the coverage fixture drives 512 flows through one IPv4 session with source ports spaced 32 apart. It verifies all workers in both directions, packet and byte counts, and ordering at a controlled rate. It can share CPUs on a smaller host. Keep this functional check separate from throughput sizing. For three-session multicast with native enabled, set `GLOBEX5GS_TEST_UPF_WORKERS=32` in the multicast fixture above. That fixture uses kernel TUN steering and verifies the owner-path replication. [Worker scaling and coverage commands](../../tests/performance/README.md#measure-native-worker-scaling) · [32-worker results](UPF-V2-PERFORMANCE.md#32-worker-follow-up)

## Profile and diagnose

~~~bash
GLOBEX5GS_PERF_PROFILER=/absolute/path/to/perf \
  bash tests/performance/run-n3-bench.sh "$BASE_BUILD" "$ADAPTER" \
  "$MONGOD" "$LOGS" tests/performance/profile.csv
GLOBEX5GS_PERF_PROFILER=strace \
  bash tests/performance/run-n3-bench.sh "$BASE_BUILD" "$ADAPTER" \
  "$MONGOD" "$LOGS" tests/performance/profile.csv
~~~

Keep traced runs separate from goodput comparisons. The WSL guest supports task-clock, context switches and software CPU-clock sampling. It exposes no hardware PMU, so cycles, instructions, cache and branch miss rates were unavailable. Emit each recorded call graph with `perf script` and collapse it with Brendan Gregg's `stackcollapse-perf.pl` before running `flamegraph.pl`. [FlameGraph upstream](https://github.com/brendangregg/FlameGraph)

The generator timestamps samples with `CLOCK_MONOTONIC` inside one kernel, so the clocks are comparable between the namespace endpoints. Percentiles reflect sampled forwarding plus endpoint scheduling and socket queueing. They are not pure network-card timestamps. Track UDP receive buffer errors, GTP-U aggregate counters, TUN drops and receiver drops independently. On external hardware, use calibrated traffic endpoints and a shared time source or hardware timestamping for one-way measurements.

## Physical acceptance

Repeat the one-session one-flow and multiple-flow cases on independently provisioned N3 and N6 endpoints with verified capacity for each offered load. Collect received goodput, loss, reordering, latency percentiles, per-core CPU, queue and driver drops, interface and IRQ locality, temperature and frequency. Compare the same release and flags on the intended bare-metal and virtual configurations. Use additional sessions only for aggregate tests. Measure sustained 6 Gbps for 60 minutes per required direction, and include concurrent PFCP modifications, release, handover, metrics scrapes and trusted multicast after the short runs are stable. The local UDP generator is limited to 120 seconds and about 33 million packet sequence numbers per case. For physical acceptance, use a calibrated independent generator and receiver that can sustain the required packet rates and duration, with the live session's GTP-U endpoints, TEIDs, QFI and assigned address. [Observed results and targets](UPF-V2-PERFORMANCE.md#qualification-gates)
