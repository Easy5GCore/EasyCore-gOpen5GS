# Native UPF v2 lab deployment

Build on the native Linux filesystem using the existing Meson/Ninja install. The same `globex5gs-upfd` executable contains both Linux dataplanes. Package and service names stay the same. The native path is opt-in while session transitions, QoS and hardware performance are being qualified. The standard `backend: socket` configuration remains available for rollback. [Core installation](INSTALLATION.md)

## Requirements

- Use a disposable Linux VM or private network namespace. The prototype supports one GTP-U bind and one dedicated persistent IP TUN. It uses Linux reuseport BPF and multiqueue TUN, with no external BPF compiler or library at runtime. Fixed queue steering owns the TUN's device-wide filter. Use a separate device if an administrator already manages that filter.
- Provision the lab TUN with `multi_queue` and ownership for the UPF service UID and GID before startup. The shipped compatibility networkd configuration creates a single-queue interface. Keep the approved lab addresses, routes and MTU when provisioning a multiqueue device. A normal host network manager should own persistent configuration.
- The UPF needs access to `/dev/net/tun` and to the permitted listener address and port. Root privileges are used to provision the disposable interface. Fixed N6 steering with multiple workers needs `CAP_BPF` where unprivileged BPF is disabled. A non-root owner of the precreated lab TUN attached and removed the filter with that capability alone. The shipped service does not grant it. For an authorized lab service, scope the capability to the UPF with a systemd drop-in. Retain the system's BPF policy. [Linux BPF syscall](https://docs.kernel.org/userspace-api/ebpf/syscall.html)

The commands below provision a new interface inside a disposable lab namespace. Select the UID/GID that will run the UPF there.

~~~bash
sudo ip tuntap add dev glbxtun mode tun multi_queue user globex5gs group globex5gs
sudo ip address add 10.30.100.1/22 dev glbxtun
sudo ip -6 address add 2001:db8:cafe::1/48 dev glbxtun
sudo ip link set dev glbxtun mtu 1400 up
ip tuntap show dev glbxtun
~~~

## UPF configuration

Merge the `performance` mapping into the existing `upf` stanza. Use CPUs available to the process and reserve capacity for PFCP, NIC interrupts and host services. The following affinity list was used in the WSL2 lab.

~~~yaml
upf:
  performance:
    backend: native
    workers: 4
    cpu_affinity: [2, 8, 9, 10]
    n6_steering: fixed
    receive_batch: 16
    transmit_batch: 16
    receive_buffer: 0
    transmit_buffer: 0
    transmit_wait_us: 2000
~~~

| Setting | Native behaviour |
| --- | --- |
| `workers` | 1–32. When omitted, an affinity list supplies the count. Without a list, the engine selects up to four workers from the effective CPU affinity mask and leaves one logical CPU available when possible. An explicit unpinned count may exceed the available logical CPUs. Startup logs when workers will share CPUs. |
| `cpu_affinity` | Optional list of distinct allowed Linux CPU IDs. Use one ID per worker if the count is explicit. Without it, the worker threads inherit the UPF process affinity. |
| `n6_steering` | `fixed` is the native default and keeps eligible downlink flows on a stable queue. `kernel` uses Linux's learned mapping for diagnostics and can reorder a flow. With one worker, no steering program is needed. |
| `receive_batch`, `transmit_batch` | Defaults of 16 for native I/O, with supported values of 1–32. |
| `receive_buffer`, `transmit_buffer` | Requested bytes per GTP-U socket. Zero preserves the Linux default. The configured resource request applies to each worker socket and the control socket. |
| `transmit_wait_us` | 0–100000, default 2000. How long one worker N3 transmit call waits for send buffer space before it drops the rest of its batch. 0 drops at once. |

With `backend: socket`, the UPF ignores `workers`, `cpu_affinity`, `transmit_wait_us` and `n6_steering` and logs a warning. They are still checked for valid values. Socket batches still apply.

A successful start logs `UPF native socket backend` with the number of workers, TUN name and batch sizes. A 32-worker configuration opens 32 TUN queues and 33 GTP-U sockets, including the control socket. Reserve capacity for the PFCP owner and leave room for per-worker buffers and socket queues when setting process limits. Missing multiqueue support, an invalid affinity layout and failure to create the reuseport group fail startup. The process may still receive noneligible traffic through the exception path. Inspect worker counters to verify that real traffic entered the native path.

~~~bash
pid=$(pgrep -x globex5gs-upfd)
readlink -f "/proc/$pid/exe"
readelf -n "/proc/$pid/exe"
ps -T -p "$pid" -o tid,comm,psr,pcpu
ss -aunmp 'sport = :2152'
curl -fsS http://127.0.0.7:9090/metrics | grep '^globex5gs_upf_native_'
~~~

Run the probes in the UPF network namespace. Worker threads are named `glbx-fwd-0` and up. The native packet and byte counters represent successful ordinary forwarding by direction. Separate counters report exception enqueues, local drops, batch calls and usage-ring backpressure. The `globex5gs_upf_native_transmit_*` counters report N3 send attempts, datagrams sent, full send buffers (`eagain`), interrupted calls (`eintr`), waits for buffer space and those that ran out, refused datagrams and transmit drops. `ss` and the TUN interface counters expose kernel queue loss outside these worker counters. [Packet ownership and remaining limits](UPF-V2-ARCHITECTURE.md)

To roll back, stop the lab UPF and select `backend: socket`. Remove any lab capability drop-in. Recreate the lab TUN with the compatibility single-queue configuration before restarting, preserving the interface addresses and routes. Graceful native shutdown detaches its steering program. Recreating the device also clears a program left by an interrupted shutdown. [Benchmark harness](../../tests/performance/README.md)
