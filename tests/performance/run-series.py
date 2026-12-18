"""Run paired native traffic endpoints against a held, provisioned N3 session."""

import argparse
import csv
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import time
from urllib.request import build_opener, ProxyHandler
from urllib.error import URLError


def process_times(pid):
    lines = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    ticks = os.sysconf("SC_CLK_TCK")
    return {name: int(lines[index]) / ticks for name, index in (("user", 11), ("system", 12))}


def process_status(pid):
    wanted = ("VmRSS", "VmHWM", "voluntary_ctxt_switches", "nonvoluntary_ctxt_switches")
    report = {}
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        field, _, value = line.partition(":")
        if field in wanted:
            report[field] = int(value.split()[0])
    contexts = ("voluntary_ctxt_switches", "nonvoluntary_ctxt_switches")
    report.update(dict.fromkeys(contexts, 0))
    for thread in Path(f"/proc/{pid}/task").iterdir():
        try:
            for line in (thread / "status").read_text().splitlines():
                field, _, value = line.partition(":")
                if field in contexts:
                    report[field] += int(value)
        except FileNotFoundError:
            continue
    return report


def thread_stats(pid):
    report = {}
    ticks = os.sysconf("SC_CLK_TCK")
    for thread in Path(f"/proc/{pid}/task").iterdir():
        tid = int(thread.name)
        try:
            command, fields = (thread / "stat").read_text().rsplit(")", 1)
            fields = fields.split()
            report[tid] = {
                "name": command.split("(", 1)[1],
                "cpus": sorted(os.sched_getaffinity(tid)),
                "last_cpu": int(fields[36]),
                "user_seconds": int(fields[11]) / ticks,
                "system_seconds": int(fields[12]) / ticks,
            }
        except (FileNotFoundError, ProcessLookupError):
            continue
    return report


def thread_cpu(before, after, elapsed):
    report = {}
    for tid, stats in after.items():
        if tid not in before:
            continue
        user = stats["user_seconds"] - before[tid]["user_seconds"]
        system = stats["system_seconds"] - before[tid]["system_seconds"]
        report[tid] = {**stats, "user_seconds": round(user, 4),
                       "system_seconds": round(system, 4),
                       "cpu_percent": round((user + system) / elapsed * 100, 2)}
    return report


def configure_threads(pid, control_cpu, worker_count, worker_cpus, prefix="glbx-fwd-"):
    initial = thread_stats(pid)
    workers = {state["name"]: state for state in initial.values()
               if state["name"].startswith(prefix)}
    expected = [f"{prefix}{index}" for index in range(worker_count)]
    if workers.keys() != set(expected):
        raise RuntimeError(f"Expected forwarding threads {expected}, found {list(workers)}")
    for name, cpu in zip(expected, worker_cpus):
        if workers[name]["cpus"] != [cpu]:
            raise RuntimeError(f"{name} affinity is {workers[name]['cpus']}, expected [{cpu}]")
    for tid, state in initial.items():
        if state["name"] not in workers:
            os.sched_setaffinity(tid, {control_cpu})
    return thread_stats(pid)


def tun_fds(pid):
    fds = []
    for fd in Path(f"/proc/{pid}/fdinfo").iterdir():
        try:
            fields = fd.read_text().splitlines()
        except FileNotFoundError:
            continue
        if any(line.partition(":")[0] == "iff" and line.partition(":")[2].strip() == "glbxtun"
               for line in fields):
            fds.append(int(fd.name))
    return sorted(fds)


def udp_stats():
    rows = [line.split() for line in Path("/proc/net/snmp").read_text().splitlines()
            if line.startswith("Udp:")]
    return {key: int(value) for key, value in zip(rows[0][1:], rows[1][1:])}


def link_stats():
    data = json.loads(subprocess.check_output(
        ["ip", "-j", "-s", "link", "show", "dev", "glbxtun"], text=True))
    counters = data[0]["stats64"]
    return {f"{direction}_{name}": counters[direction][name]
            for direction in ("rx", "tx") for name in ("packets", "bytes", "errors", "dropped")}


def upf_metrics():
    gtpu_prefix = "globex5gs_upf_gtpu_"
    native_prefix = "globex5gs_upf_native_"
    gtpu, workers = {}, {}
    opener = build_opener(ProxyHandler({}))
    try:
        with opener.open("http://127.0.0.7:9090/metrics", timeout=0.3) as stream:
            lines = stream.read().decode("ascii").splitlines()
    except (OSError, URLError):
        return gtpu, workers
    for line in lines:
        if line.startswith(gtpu_prefix):
            name, value, *_ = line.split()
            gtpu[name.removeprefix(gtpu_prefix)] = int(float(value))
        elif line.startswith(native_prefix):
            sample, value, *_ = line.split()
            name, _, labels = sample.removeprefix(native_prefix).partition("{")
            worker = re.search(r'(?:^|,)worker="([0-9]+)"', labels)
            if worker:
                workers.setdefault(worker[1], {})[name.removesuffix("_total")] = int(float(value))
    return gtpu, workers


def sample_start(pid):
    return time.monotonic(), thread_stats(pid), upf_metrics()


def sample_end(pid, sample):
    started, threads, (gtpu, workers) = sample
    elapsed = time.monotonic() - started
    after = thread_stats(pid)
    final_gtpu, final_workers = upf_metrics()
    return {
        "upf_sample_seconds": round(elapsed, 4),
        "upf_threads": thread_cpu(threads, after, elapsed),
        "upf_io_metrics": difference({name: value for name, value in gtpu.items()
                                      if name in final_gtpu}, final_gtpu),
        "upf_worker_counters": {
            worker: {name: value - workers.get(worker, {}).get(name, 0)
                     for name, value in counters.items()}
            for worker, counters in final_workers.items()
        },
    }


def sgwu_sample_start(pid):
    return time.monotonic(), process_times(pid), thread_stats(pid)


def sgwu_sample_end(pid, sample):
    started, times, threads = sample
    elapsed = time.monotonic() - started
    return {
        "sgwu_cpu_seconds": difference(times, process_times(pid)),
        "sgwu_threads": thread_cpu(threads, thread_stats(pid), elapsed),
    }


def difference(before, after):
    return {key: after[key] - value for key, value in before.items()}


def leg(sender, receiver, size, seconds):
    if sender["sent"] <= 0 or receiver["received"] <= 0:
        raise RuntimeError(f"No validated user-plane traffic: sender={sender!r}, receiver={receiver!r}")
    good = receiver["received"]
    return {
        "offered_pps": round(sender["offered"] / seconds, 3),
        "sent_pps": round(sender["sent"] / seconds, 3),
        "received_pps": round(good / seconds, 3),
        "loss_percent": round(100 * (sender["sent"] - good) / sender["sent"], 5),
        "inner_mbps": round(good * size * 8 / seconds / 1e6, 3),
        "application_mbps": round(good * (size - 28) * 8 / seconds / 1e6, 3),
        "sender": sender,
        "receiver": receiver,
    }


def profile_command(profiler, pid, path):
    if profiler == "strace":
        return ["strace", "-f", "-c", "-o", str(path.with_suffix(".strace")), "-p", str(pid)]
    return [profiler, "record", "-F", "199", "-e", "cpu-clock", "--call-graph", "dwarf,8192",
            "-o", str(path.with_suffix(".perf.data")), "-p", str(pid)]


def create_ue_link(ue):
    for command in (
        ["ip", "netns", "add", "perf-ue"],
        ["ip", "-n", "perf-ue", "link", "set", "lo", "up"],
        ["ip", "netns", "exec", "perf-ue", "ip", "tuntap", "add", "name", "perf-ue0", "mode", "tun"],
        ["ip", "-n", "perf-ue", "link", "set", "perf-ue0", "mtu", "1400", "up"],
        ["ip", "-n", "perf-ue", "addr", "add", f"{ue}/22", "dev", "perf-ue0"],
        ["ip", "-n", "perf-ue", "route", "add", "192.0.2.0/24", "via", "10.30.100.1"],
    ):
        subprocess.run(command, check=True)


def tcp_case(binary, iperf, lab, state, cpus, pid, case, sgwu_pid=None):
    if not iperf:
        raise ValueError("TCP fixture requires iperf3 on PATH or GLOBEX5GS_PERF_IPERF3")
    if not case["name"].replace("_", "").replace("-", "").isalnum():
        raise ValueError("invalid TCP case label")
    iperf = Path(iperf).resolve(strict=True)
    args = [str(iperf)]
    library = iperf.parent.parent / "lib/x86_64-linux-gnu"
    if library.is_dir():
        args = ["env", f"LD_LIBRARY_PATH={library}", *args]
    seconds, parallel = int(case["seconds"]), int(case["flows"])
    reverse = case["mode"] == "tcp-dl"
    name = case["name"]
    ue, lan, *gtp = state
    adapter = Path(binary).with_name("n3-tun")
    command = ["taskset", "-c", str(cpus[1]), str(adapter), *gtp]
    listener = ["ip", "netns", "exec", "perf-lan", "taskset", "-c", str(cpus[3]),
                *args, "-s", "-1", "-B", lan, "-J"]
    client = ["ip", "netns", "exec", "perf-ue", "taskset", "-c", str(cpus[2]),
              *args, "-c", lan, "-t", str(seconds), "-P", str(parallel), "-M", "1300", "-J"]
    if reverse:
        client.append("-R")
    with ((lab / f"{name}.stderr").open("w") as errors,
          subprocess.Popen(command, stdout=subprocess.PIPE, stderr=errors, text=True) as bridge,
          subprocess.Popen(listener, stdout=subprocess.PIPE, stderr=errors, text=True) as server):
        if bridge.stdout.readline().strip() != "ready":
            raise RuntimeError("the test UE's N3/TUN adapter failed to start")
        try:
            for _ in range(50):
                result = subprocess.check_output(
                    ["ip", "netns", "exec", "perf-lan", "ss", "-n", "-l", "-t", "sport", "=", ":5201"],
                    text=True,
                )
                if ":5201" in result:
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError("iperf3 listener failed to start")
            upf_before = process_times(pid)
            bridge_before = process_times(bridge.pid)
            upf_sample = sample_start(pid)
            sgwu_sample = sgwu_sample_start(sgwu_pid) if sgwu_pid else None
            output = subprocess.check_output(client, text=True, stderr=errors, timeout=seconds + 12)
            upf_cpu = difference(upf_before, process_times(pid))
            upf_observed = sample_end(pid, upf_sample)
            sgwu_observed = sgwu_sample_end(sgwu_pid, sgwu_sample) if sgwu_pid else {}
            bridge_cpu = difference(bridge_before, process_times(bridge.pid))
            peer = server.communicate(timeout=8)[0]
            (lab / f"{name}.client.json").write_text(output)
            (lab / f"{name}.server.json").write_text(peer)
            client_data, server_data = json.loads(output), json.loads(peer)
            if "error" in client_data or "error" in server_data:
                raise RuntimeError(f"iperf3 reported an error, see {lab}/{name}.client.json")
            if any(link["remote_host"] != ue for link in server_data["start"]["connected"]):
                raise RuntimeError("test LAN peer saw a translated UE address")
            bridge.terminate()
            adapter_stats = json.loads(bridge.communicate(timeout=4)[0])
            return {
                "name": name, "mode": case["mode"], "flows": parallel, "seconds": seconds,
                "application_mbps": client_data["end"]["sum_received"]["bits_per_second"] / 1e6,
                "tcp_retransmits": client_data["end"]["sum_sent"].get("retransmits"),
                "upf_cpu_seconds": upf_cpu, "adapter_cpu_seconds": bridge_cpu,
                "adapter": adapter_stats, **upf_observed, **sgwu_observed,
            }
        finally:
            for process in (server, bridge):
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=4)


def run_case(binary, lab, state, cpus, profiler, pid, case, sgwu_pid=None):
    name, mode, size, pps, seconds, flows = (case[key] for key in
                                            ("name", "mode", "inner_bytes", "pps", "seconds", "flows"))
    if not name.replace("_", "").replace("-", "").isalnum() or mode not in ("ul", "dl", "bidir"):
        raise ValueError(f"invalid benchmark case {name}")
    size, pps, seconds, flows = map(int, (size, pps, seconds, flows))
    gate = lab / f"{name}.start"
    gnb_mode = {"ul": "tx", "dl": "rx", "bidir": "both"}[mode]
    lan_mode = {"ul": "rx", "dl": "tx", "bidir": "both"}[mode]
    common = [*state, *map(str, (size, pps, seconds, flows))]
    gnb = [binary, "gnb", gnb_mode, *common, str(cpus[1]), str(cpus[2]), str(gate)]
    lan = ["ip", "netns", "exec", "perf-lan", binary, "lan", lan_mode, *common,
           str(cpus[3]), str(cpus[4]), str(gate)]
    port_stride = int(case.get("source_port_stride") or 1)
    if port_stride != 1:
        gnb.append(str(port_stride))
        lan.append(str(port_stride))
    children = []
    tracer = None
    with (lab / f"{name}.stderr").open("w") as diagnostics:
        try:
            for command in (gnb, lan):
                children.append(subprocess.Popen(
                    command, stdout=subprocess.PIPE, stderr=diagnostics, text=True))
            for child in children:
                if child.stdout.readline().strip() != "ready":
                    raise RuntimeError(f"traffic process failed before the start barrier: {child.args}")
            if profiler:
                tracer = subprocess.Popen(profile_command(profiler, pid, lab / name),
                                          stderr=diagnostics, stdout=subprocess.DEVNULL)
                time.sleep(0.15)
            before = process_times(pid)
            before_status = process_status(pid)
            before_udp = udp_stats()
            before_tun = link_stats()
            upf_sample = sample_start(pid)
            sgwu_sample = sgwu_sample_start(sgwu_pid) if sgwu_pid else None
            gate_tmp = gate.with_suffix(".tmp")
            gate_tmp.write_text(f"{time.monotonic_ns() + 250_000_000}\n")
            gate_tmp.replace(gate)
            results = []
            for child in children:
                output, _ = child.communicate(timeout=seconds + 10)
                if child.returncode:
                    raise subprocess.CalledProcessError(child.returncode, child.args)
                results.append(json.loads(output))
            final_status = process_status(pid)
            upf_observed = sample_end(pid, upf_sample)
            sgwu_observed = sgwu_sample_end(sgwu_pid, sgwu_sample) if sgwu_pid else {}
            outcome = {
                "name": name, "mode": mode, "pps_target_per_direction": pps,
                "inner_bytes": size, "flows": flows, "seconds": seconds,
                "source_port_stride": port_stride,
                "upf_cpu_seconds": difference(before, process_times(pid)),
                "upf_process": final_status,
                "upf_context_switches": {
                    key: final_status[key] - before_status[key]
                    for key in before_status if key.endswith("_switches")
                },
                "upf_namespace_udp": difference(before_udp, udp_stats()),
                "upf_tun": difference(before_tun, link_stats()),
                **upf_observed,
                **sgwu_observed,
            }
            if mode in ("ul", "bidir"):
                outcome["uplink"] = leg(results[0], results[1], size, seconds)
            if mode in ("dl", "bidir"):
                outcome["downlink"] = leg(results[1], results[0], size, seconds)
            return outcome
        finally:
            for child in children:
                if child.poll() is None:
                    child.terminate()
                child.wait(timeout=4)
            if tracer is not None and tracer.poll() is None:
                tracer.send_signal(signal.SIGINT)
                tracer.wait(timeout=5)


def verify_packet_order(record):
    workers = record["upf_worker_counters"]
    native_threads = any(thread["name"].startswith("glbx-fwd-")
                         for thread in record["upf_threads"].values())
    if native_threads and not workers:
        raise RuntimeError(f"{record['name']}: native worker measurements are unavailable")
    for direction in ("uplink", "downlink"):
        if direction not in record:
            continue
        receiver = record[direction]["receiver"]
        if any(receiver[value] for value in ("duplicates", "reordered", "invalid")):
            raise RuntimeError(f"{record['name']}: {direction} packet order or validation failed")
        if any(count == 0 for count in receiver["received_by_flow"]):
            raise RuntimeError(f"{record['name']}: at least one {direction} flow received no packets")
        if workers and record["flows"] == 1:
            active = sum(counters.get(direction + "_packets", 0) > 0
                         for counters in workers.values())
            if active != 1:
                raise RuntimeError(f"{record['name']}: {direction} single flow used {active} workers")


def verify_worker_coverage(record, worker_count):
    verify_packet_order(record)
    workers = record["upf_worker_counters"]
    if workers.keys() != {str(index) for index in range(worker_count)}:
        raise RuntimeError(f"{record['name']}: expected all {worker_count} worker metric labels")
    if any(worker["drops"] for worker in workers.values()):
        raise RuntimeError(f"{record['name']}: native workers dropped packets")

    for direction in ("uplink", "downlink"):
        leg = record[direction]
        count = 0
        for index, worker in workers.items():
            packets = worker[direction + "_packets"]
            if packets <= 0:
                raise RuntimeError(f"{record['name']}: worker {index} did not forward {direction}")
            if worker[direction + "_bytes"] != packets * record["inner_bytes"]:
                raise RuntimeError(f"{record['name']}: worker {index} {direction} byte count differs")
            count += packets
        sender, receiver = leg["sender"], leg["receiver"]
        if not (count == receiver["received"] == sender["sent"] == sender["offered"]):
            raise RuntimeError(f"{record['name']}: {direction} packet totals differ at worker or endpoint")
        if receiver["socket_drop"]:
            raise RuntimeError(f"{record['name']}: {direction} receiver reported socket drops")


def cpu_list(text):
    return [int(cpu) for cpu in text.split(",")] if text else []


def optional_int(text):
    return int(text) if text else 0


def parse_arguments():
    # run-n3-bench.sh passes every option, empty when unset.
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--traffic", required=True, help="the n3-traffic generator")
    parser.add_argument("--matrix", required=True, help="CSV of benchmark cases")
    parser.add_argument("--lab", required=True, type=Path, help="output directory of this run")
    parser.add_argument("--cpus", required=True, type=cpu_list,
                        help="UPF,gNB TX,gNB RX,LAN TX,LAN RX")
    parser.add_argument("--profiler", default="")
    parser.add_argument("--iperf", default="", help="iperf3 for TCP cases")
    parser.add_argument("--workers", type=optional_int, default=0, help="native UPF workers")
    parser.add_argument("--worker-cpus", type=cpu_list, default=[])
    parser.add_argument("--sgwu-cpu", type=cpu_list, default=[], help="SGW-U main thread")
    parser.add_argument("--sgwu-worker-cpus", type=cpu_list, default=[])
    return parser.parse_args()


def main():
    args = parse_arguments()
    binary, matrix, lab, cpus = args.traffic, args.matrix, args.lab, args.cpus
    profiler, iperf = args.profiler, args.iperf
    worker_count, worker_cpus = args.workers, args.worker_cpus
    sgwu_pid = None
    sgwu_cpus = []
    sgwu_worker_cpus = args.sgwu_worker_cpus
    if (lab / "sgwu.pid").exists():
        # EPC: the SGW-U control thread gets its own CPU next to the UPF's.
        sgwu_pid = int((lab / "sgwu.pid").read_text().strip())
        sgwu_cpus = args.sgwu_cpu
    if len(cpus) != 5:
        raise ValueError("specify 5 distinct allowed CPU IDs: UPF,gNB TX,gNB RX,LAN TX,LAN RX")
    assignment = cpus + worker_cpus + sgwu_cpus + sgwu_worker_cpus
    if len(set(assignment)) != len(assignment) or not set(assignment) <= os.sched_getaffinity(0):
        raise ValueError("UPF, SGW-U, endpoint and forwarding CPUs must all be distinct and allowed")
    pid = int((lab / "upf.pid").read_text().strip())
    threads = configure_threads(pid, cpus[0], worker_count, worker_cpus)
    sgwu_threads = {}
    if sgwu_pid:
        sgwu_threads = configure_threads(sgwu_pid, sgwu_cpus[0], len(sgwu_worker_cpus),
                                         sgwu_worker_cpus, prefix="glbx-relay-")
    queues = tun_fds(pid)
    if len(queues) < worker_count:
        raise RuntimeError(f"Expected at least {worker_count} N6 descriptors, found {queues}")
    capability_fields = ("CapEff:", "CapAmb:")
    capabilities = dict(line.split() for line in Path(f"/proc/{pid}/status").read_text().splitlines()
                        if line.startswith(capability_fields))
    (lab / "upf-layout.json").write_text(json.dumps({
        "pid": pid,
        "executable": os.readlink(f"/proc/{pid}/exe"),
        "cgroup": Path(f"/proc/{pid}/cgroup").read_text().splitlines(),
        "capabilities": capabilities,
        "worker_count": worker_count,
        "worker_cpus": worker_cpus,
        "threads": threads,
        "tun_fds": queues,
        "sgwu_pid": sgwu_pid,
        "sgwu_executable": os.readlink(f"/proc/{sgwu_pid}/exe") if sgwu_pid else None,
        "sgwu_worker_cpus": sgwu_worker_cpus,
        "sgwu_threads": sgwu_threads,
    }, indent=2) + "\n")
    state = (lab / "state").read_text().split()
    if len(state) != 6:
        raise ValueError(f"unexpected session state {state!r}")
    # The fixture emits UE IPv4, gNB or eNB IPv4, the UPF N3 or SGW-U S1-U
    # IPv4, the uplink and downlink TEIDs, and the QFI (0 for an EPC bearer).
    state.insert(1, "192.0.2.2")
    with open(matrix, newline="") as stream:
        cases = list(csv.DictReader(stream))
    for case in cases:
        if case.get("verify_workers") and (
                int(case["verify_workers"]) != worker_count or case["mode"] != "bidir"):
            raise ValueError(f"{case['name']}: requires {case['verify_workers']} native workers and bidirectional UDP")
    tcp_modes = ("tcp-ul", "tcp-dl")
    if any(case["mode"] in tcp_modes for case in cases):
        create_ue_link(state[0])
    with (lab / "measurements.jsonl").open("w") as results:
        for case in cases:
            if case["mode"] in tcp_modes:
                record = tcp_case(binary, iperf or shutil.which("iperf3"), lab, state, cpus, pid,
                                  case, sgwu_pid)
            else:
                record = run_case(binary, lab, state, cpus, profiler, pid, case, sgwu_pid)
            text = json.dumps(record, sort_keys=True)
            print(text, flush=True)
            results.write(text + "\n")
            results.flush()
            if case.get("verify_workers"):
                verify_worker_coverage(record, worker_count)
            elif case.get("verify_order") == "yes":
                verify_packet_order(record)


if __name__ == "__main__":
    main()
