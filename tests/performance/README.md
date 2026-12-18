# Isolated N3 performance fixture

The fixture establishes one simulated UE and one PDU session through the existing NAS, NGAP, SMF and PFCP test paths. It retains the provisioned session while traffic endpoints use the real N3 UDP socket and the Linux N6 TUN and veth path. Linux namespaces isolate the lab. The fixture uses one disposable MongoDB and synthetic subscriber. Keep output directories and packet traces private and outside Git.

## Run a comparison

Use an already-built native Linux release tree with the existing registration test. Prepare one adapter from the frozen baseline and reuse it with both test binaries. The prepare script compiles a copy of the multi-UE fixture with one UE and a hold point, then links it against the existing test objects under the release tree. The new adapter and traffic endpoints are written to `ADAPTER_DIR`.

```bash
python3 tests/performance/prepare.py "$BASE_BUILD" "$ADAPTER_DIR"
bash tests/performance/run-n3-bench.sh \
  "$BASE_BUILD" "$ADAPTER_DIR" "$MONGOD" "$LOG_DIR" tests/performance/matrix.csv

GLOBEX5GS_PERF_RX_BATCH=16 GLOBEX5GS_PERF_TX_BATCH=16 \
bash tests/performance/run-n3-bench.sh \
  "$BASE_BUILD" "$ADAPTER_DIR" "$MONGOD" "$LOG_DIR" tests/performance/matrix.csv \
  "$CANDIDATE_BUILD/src/upf/globex5gs-upfd"
```

Supply absolute paths for the existing build, MongoDB binary and log directory. The runner selects a candidate UPF only in the disposable mount namespace, using its own release libraries. Other network functions, test state, CPU assignments, generator and matrix are shared. Copy this test directory into the Linux scratch workspace before changing any scripts used by active runs.

- `quick.csv` checks uplink, downlink and simultaneous bidirectional connectivity at a low offered rate before a long run.
- `matrix.csv` exercises 64-, 512- and 1,400-byte inner IP packets, one or 16 flows, and repeated high-rate runs.
- `GLOBEX5GS_PERF_CPUS` sets five distinct logical CPU IDs for UPF, gNB transmit, gNB receive, LAN transmit and LAN receive. The example default is `2,4,5,6,7`. Record available CPUs and concurrent workload for each comparison.
- `GLOBEX5GS_PERF_RX_BATCH`, `GLOBEX5GS_PERF_TX_BATCH`, `GLOBEX5GS_PERF_RX_BUFFER` and `GLOBEX5GS_PERF_TX_BUFFER` generate optional candidate `upf.performance` settings in the scratch YAML. Measure the one-packet and batched cases against the same effective socket capacities. Check `upf-sockets.txt` for Linux's reported capacities, including its buffer accounting, and keep any intentionally tuned run separate.

## Measure native worker scaling

Use `worker-smoke.csv` to verify worker startup and low-rate flow distribution. Use `worker-scaling.csv` with the same reference build, adapter, candidate release binary, CPU placement and offered load for each run. It exercises one, 16 and 64 inner UDP flows through one PDU session and one outer N3 UDP flow. It also includes bidirectional traffic and 64-byte packets. Set `GLOBEX5GS_PERF_WORKER_CPUS` to one CPU ID per configured worker. The runner requests the native backend, creates the private N6 TUN with multiqueue enabled, and uses the first CPU in `GLOBEX5GS_PERF_CPUS` for the UPF control and housekeeping threads. Choose forwarding CPUs and endpoint CPUs on distinct physical cores where the host topology is available.

```bash
export GLOBEX5GS_PERF_CPUS=3,4,5,6,7
export GLOBEX5GS_PERF_RX_BATCH=16 GLOBEX5GS_PERF_TX_BATCH=16
export GLOBEX5GS_PERF_AMBR_GBPS=20
for workers in 2 2,8 2,8,9,10 2,8,9,10,11,12,13,14; do
  GLOBEX5GS_PERF_WORKER_CPUS="$workers" GLOBEX5GS_PERF_NATIVE_STEERING=fixed \
    bash tests/performance/run-n3-bench.sh "$BASE_BUILD" "$ADAPTER_DIR" \
      "$MONGOD" "$LOG_DIR" tests/performance/worker-scaling.csv "$CANDIDATE_UPF"
done
```

Run the same matrix and AMBR setting against the frozen Phase 0.7 binary with `GLOBEX5GS_PERF_WORKER_CPUS` and `GLOBEX5GS_PERF_NATIVE_STEERING` unset. Use CPU 2 for the reference UPF if native forwarding starts at CPU 2. The AMBR option adjusts the synthetic UE and held session in the disposable database. Native benchmark runs default to `fixed` steering. This mode grants only `CAP_BPF` to the disposable registration process group so it can load the verified N6 steering program. For diagnostics, use `kernel` to exercise Linux's learned TUN queue selection. A 16-worker run needs at least 21 distinct allowed CPUs in this fixture to keep control and the four traffic endpoints isolated from the workers.

`upf-layout.json` records the live executable, cgroup, actual worker affinities and TUN descriptors. `upf-loaded.sha256` verifies the executable selected by the lab. `tun-active.txt` and `upf-sockets.txt` show link and socket information after session setup. Each measurement records per-thread user and system CPU time and the change in worker counters between the two scrapes. UDP measurements also record delivered packets per inner flow. Per-thread CPU utilization covers the sample interval, including endpoint drain. Use delivered rate, loss and per-worker direction counters together when assessing scaling. The UDP sender is limited by the processing capacity of each pinned endpoint. Hardware cycles, instructions and queue occupancy require support from the measurement host and backend.

Generate a CSV for plotting delivered throughput by worker count with `python3 tests/performance/summarize-scaling.py "$REFERENCE_RUN" "$NATIVE_RUN_1" "$NATIVE_RUN_2" "$NATIVE_RUN_4" "$NATIVE_RUN_8" > "$LOG_DIR/scaling.csv"`. Supply each run's specific `n3-series.*` directory. Compare identical cases and direction. A blank active-worker column means worker packet metrics were unavailable for that sample.

Use `worker-order.csv` to check one downlink flow across the TUN learned-flow ageing window after uplink activity, then check 16 bidirectional flows. It fails on reordering, duplicates, invalid receive packets, missing flows, or changes in the worker handling a single flow during the case. Use `worker-soak.csv` for a separate 60-second bidirectional run with 16 flows within the held single session.

## Measure the EPC user plane

Prepare a separate adapter with `--epc`. It holds one EPS default bearer from the IPv4v6 attach fixture and replaces the simulated eNB's GTP-U socket with the traffic endpoints. Pass `--epc` to the runner to send S1-U to the SGW-U, which relays S5/S8-U to the UPF. Bearers with QFI 0 use the 8-byte G-PDU header. The same matrices apply.

```bash
python3 tests/performance/prepare.py --epc "$BASE_BUILD" "$EPC_ADAPTER_DIR"
GLOBEX5GS_PERF_WORKER_CPUS=8,9,10,11 \
GLOBEX5GS_PERF_SGWU="$CANDIDATE_BUILD/src/sgwu/globex5gs-sgwud" \
GLOBEX5GS_PERF_SGWU_WORKER_CPUS=12,13,14,15 \
  bash tests/performance/run-n3-bench.sh --epc "$BASE_BUILD" "$EPC_ADAPTER_DIR" \
    "$MONGOD" "$LOG_DIR" tests/performance/worker-scaling.csv "$CANDIDATE_UPF"
```

`GLOBEX5GS_PERF_SGWU` selects a candidate SGW-U in the disposable mount namespace. `GLOBEX5GS_PERF_SGWU_WORKER_CPUS` requests its native backend with one worker per listed CPU. `GLOBEX5GS_PERF_SGWU_CPU` pins the SGW-U control thread and defaults to CPU 3. Omit the SGW-U variables to measure the socket SGW-U, and omit the UPF worker CPUs and candidate to measure the socket UPF. Each measurement then adds the SGW-U's CPU time and per-thread use. `sgwu-loaded.sha256` verifies the running SGW-U. [Design and results](../../docs/globex5gs/EPC-NATIVE-USERPLANE.md)

## Check the 32-worker limit

Prepare a fresh adapter with the current `prepare.py` to build the traffic endpoints with 512-flow support. The coverage matrix sends 512 flows in both directions through one session, first with 64-byte and then with 1,400-byte inner IP packets. Source ports range from 46,000 to 62,352 in steps of 32 to exercise steering when their low five bits are identical. The test checks all 32 forwarding workers in each direction, per-worker byte totals, equality with endpoint packet counts, delivery of every flow, and absence of loss or reordering. The other matrices retain consecutive source ports.

```bash
unset GLOBEX5GS_PERF_WORKER_CPUS GLOBEX5GS_PERF_NATIVE_STEERING
bash tests/performance/run-n3-bench.sh --workers 32 \
  "$BASE_BUILD" "$ADAPTER_DIR" "$MONGOD" "$LOG_DIR" tests/performance/worker-32.csv "$CANDIDATE_UPF"
```

`--workers 32` uses fixed steering and leaves forwarding worker affinity to the kernel. The control and traffic endpoints keep their five configured CPU pins. The test can oversubscribe the available CPUs and checks forwarding coverage and accounting. Use the pinned matrices to measure scaling.

## Separate profiling and TCP fixtures

Set `GLOBEX5GS_PERF_PROFILER=strace` for syscall counts or set it to the absolute path of a Linux `perf` binary for software CPU-clock samples. Run these separately using `profile.csv`. Tracing changes timing and queue loss, so use its syscall counts and stacks for attribution.

Use `tcp.csv` for one and four streams or `worker-tcp.csv` for one and 16 streams in both directions. Set `GLOBEX5GS_PERF_IPERF3` to the absolute path of an installed or extracted iperf3 binary when needed. The client runs in a separate UE namespace, with a native adapter carrying that Linux TUN over the provisioned N3 session. LAN iperf3 checks the original UE source address. The runner records adapter CPU, forwarding, and errors separately.

The JSONL measurements distinguish offered, sent and received rates, inner IP and application throughput, duplicate and reordered packets, sampled one-way latency, process CPU, TUN errors and drops, UDP errors and supported UPF I/O counters. One-way timestamps come from the same Linux monotonic clock, one stamp per send burst. These results cover the software N3 and N6 path using loopback and veth. The virtual endpoints, their CPU use, local socket queues and operating-system scheduling affect the observed ceiling. Hardware and over-the-air evaluation require an independent lab run.
