# Linux forwarding and service installation

EasyCore-gOpen5GS uses `glbxtun` for the default routed user plane. The primary IPv4 network is `10.30.100.0/22`, with gateway `10.30.100.1` and broadcast address `10.30.103.255`. The networkd definition gives the `globex5gs` service user and group access to the TUN device. It preserves the existing IPv6 gateway `2001:db8:cafe::1/48`.

## Installation behavior

| Installation | Persistent forwarding default | Immediate action |
| --- | --- | --- |
| Native privileged Linux source install | `/usr/local/lib/sysctl.d/90-globex5gs-forwarding.conf` | Installs the two forwarding defaults, applies effective values, and reads them back. On systemd hosts it also provisions the `globex5gs` account and group, creates private log directories, and installs the service and networkd definitions. |
| Native Debian package configuration | `/usr/lib/sysctl.d/90-globex5gs-forwarding.conf` | The common package applies and verifies the defaults during configuration. |
| Unprivileged, staged, cross-built, container or chroot installation | Package artifacts can be prepared in the staging tree. | Live kernel and host service configuration are skipped. |

Meson's `install_host_configuration` option defaults to `true`. Set `-Dinstall_host_configuration=false` for a private development build that may be installed with elevated privileges. The live source install applies regardless of the application prefix. WSL is detected as a container by systemd and skips live configuration.

An eligible installation considers only `net.ipv4.ip_forward` and `net.ipv6.conf.all.forwarding`. It resolves same-name drop-ins by directory precedence, then considers later filenames and the legacy `/etc/sysctl.conf`. A later disabling assignment or a mask in `/etc/sysctl.d` is reported and leaves that live key alone. The installer skips redundant writes and verifies both keys independently. Linux applies its host/router behavior when a forwarding setting changes. [sysctl.d precedence](https://www.freedesktop.org/software/systemd/man/latest/sysctl.d.html) · [Linux IP sysctls](https://docs.kernel.org/networking/ip-sysctl.html)

With IPv6 forwarding enabled, an uplink using `accept_ra=1` stops accepting Router Advertisements. That can affect SLAAC and default routes learned through RA. An administrator whose design requires both routing and RA-based uplink configuration can evaluate `accept_ra=2` for that specific interface. The installer leaves `accept_ra` to the administrator. [Linux IPv6 router advertisement settings](https://docs.kernel.org/networking/ip-sysctl.html)

Source installation places the 18 NF units in the detected system unit directory and the two networkd definitions in `/usr/lib/systemd/network`. The source installer leaves service activation to the operator. The forwarding drop-in configures IP routing. Firewall policy, NAT, uplink routing and attachment to a RAN require separate site configuration and authorization.

### Systems that use another network manager

Linux UPF attaches to a TUN but relies on the host to configure its gateway addresses. The networkd definitions create the persistent TUN on hosts using networkd. On other hosts, provision it through the existing network manager before starting UPF. Use the account that runs UPF and match the addresses in its YAML configuration. The UPF unit orders itself after networkd when networkd participates in startup.

For a new TUN in an authorized disposable lab using the defaults and the `globex5gs` account, run the following. If the device already exists, verify its ownership and addresses against UPF configuration.

```bash
if ! ip link show dev glbxtun >/dev/null 2>&1; then
    sudo ip tuntap add name glbxtun mode tun user globex5gs group globex5gs &&
        sudo ip address add 10.30.100.1/22 dev glbxtun &&
        sudo ip -6 address add 2001:db8:cafe::1/48 dev glbxtun &&
        sudo ip link set dev glbxtun mtu 1400 up
fi
```

This lab setup persists across UPF restarts and requires the network manager to recreate it after a reboot. The networkd template and manual example above provide the single-queue compatibility TUN. The experimental native backend needs a multiqueue IP TUN, even in a one-worker configuration. [Native UPF lab TUN setup](UPF-V2-DEPLOYMENT.md#requirements)

## Verify on the intended lab machine

```bash
sysctl net.ipv4.ip_forward net.ipv6.conf.all.forwarding
systemctl list-unit-files 'globex5gs-*.service'
ip -brief address show dev glbxtun
```

Both effective forwarding values should read `1` when the administrator allows the installer defaults. Run the TUN check after the network manager configures the device. To reverse a source installation's forwarding policy, remove only its drop-in or mask its basename in `/etc/sysctl.d`. Reconcile live forwarding with the site's recorded pre-install settings. Package removal leaves responsibility for the live value with the operator because other routing workloads may depend on it.

Phase 0.5 validation used a private WSL PID, mount and network namespace with temporary sysctl directories and an overlay for `/etc`. Both forwarding values changed from `0` to `1`, an unrelated sysctl remained unchanged, and the second installation was idempotent. Tests covered later IPv4 and IPv6 overrides, a same-name mask, the package drop-in location, and skipped WSL, staged, non-root and container cases. The source hook installed 18 units and two networkd files into temporary directories, and the sandbox service user opened a TUN with the configured ownership. The enclosing WSL forwarding values were checked before and after.

In a separate simulated boot, the installed systemd 249 loader read the canonical drop-in from each vendor directory and changed a fresh network namespace from `0/0` to `1/1`. Removing the file and reloading left existing live values at `1/1`. From a simulated fresh state, the loader left the values at `0/0` after removal. The test also confirmed that later administrator overrides and a same-name mask take effect and that an unrelated key and the enclosing namespace stayed unchanged.
