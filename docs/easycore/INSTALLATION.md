# Install EasyCore-gOpen5GS

Use a dedicated Linux host or VM for an operational lab core. The commands below assume a reviewed EasyCore-gOpen5GS checkout and Ubuntu 22.04 on x86-64, the environment used for package and staged-install validation. Build packages for the same distribution release and architecture as the target. For WSL2, containers, CI, or a build workstation, use the private build and isolated tests. [Development environment](DEVELOPMENT.md) · [Package validation](PHASE-0.5.md#core-build-and-installation-evidence)

## Choose an installation path

| Path | Use it for | What it changes |
| --- | --- | --- |
| [Debian or Ubuntu packages](#build-and-install-debian-or-ubuntu-packages) | Package-managed installation and upgrades | Installs the core and service files. On eligible hosts, package configuration applies the forwarding defaults and reloads an already active networkd. |
| [Native source install](#build-and-install-from-source) | System installation from a reviewed source revision | Installs the core and, on eligible Linux systemd hosts, provisions the service account, units, and networkd definitions. Eligible native Linux installs also apply forwarding defaults. |
| [Staged or private install](#stage-or-install-privately) | Inspecting build outputs or running isolated tests | Installs into a staging directory or private prefix. The examples skip live host configuration. |

The core installers leave initial service activation to the administrator. Plan the MongoDB endpoint, lab PLMN and tracking area, management and RAN bind addresses, UE subnets, and LAN return routes before starting the core. Native package and source installs can change IPv4 and IPv6 forwarding during installation. Review the effect on existing routes and IPv6 Router Advertisement settings first. [Linux forwarding and administrator overrides](FORWARDING.md)

## Build prerequisites

On an Ubuntu 22.04 build host, install the core build dependencies below. Run build commands as your regular user from the repository root. Keep the source and build tree on a native Linux filesystem.

~~~bash
sudo apt update
sudo apt install build-essential git cmake pkg-config python3 meson ninja-build flex bison \
  libsctp-dev libgnutls28-dev libgcrypt20-dev libssl-dev libidn11-dev \
  libmongoc-dev libbson-dev libyaml-dev libnghttp2-dev libmicrohttpd-dev \
  libcurl4-gnutls-dev libtins-dev libtalloc-dev libc-ares-dev
~~~

Provision a reachable MongoDB server separately from the build dependencies. The isolated lab used MongoDB Community 8.0. For a local Ubuntu server, follow the vendor's instructions for your Ubuntu release and bind the database to the intended management or loopback address. Install `iproute2` and `procps` on minimal target images for the network checks below. [MongoDB Community installation](https://www.mongodb.com/docs/v8.0/tutorial/install-mongodb-on-ubuntu/) · [Private lab MongoDB](DEVELOPMENT.md#private-mongodb-and-tests)

Meson may download subprojects when they are absent. For a reproducible or offline build, seed the approved dependency revisions before configuration and use `--wrap-mode=nodownload`. [Dependency revisions](DEVELOPMENT.md#reproduce-the-linux-baseline)

## Build and install Debian or Ubuntu packages

Use a fresh checkout whose parent directory is reserved for one package build. The build writes the binary packages and `.changes` manifest to that parent directory. The `globex5gs` metapackage depends on same-version component packages. The recipe runs the core unit suite during the build. [Build dependencies and package names](../../debian/control) · [Package build rules](../../debian/rules)

~~~bash
sudo apt install debhelper fakeroot
dpkg-checkbuilddeps
dpkg-buildpackage -b -uc -us
~~~

Inspect the generated manifest and install the matching local package set in one APT transaction. This Bash example runs from the source directory when building on the target. On a separate target, copy the reviewed packages to a dedicated directory and adjust the paths. If your site already provides these packages through a configured APT repository, use `sudo apt install globex5gs`.

~~~bash
mapfile -t packages < <(find .. -maxdepth 1 -type f -name 'globex5gs*.deb' \
  ! -name '*-dbgsym_*' ! -name 'globex5gs-dbg_*' -print | sort)
if ((${#packages[@]})); then
  sudo apt install "${packages[@]}"
else
  printf '%s\n' 'No EasyCore-gOpen5GS binary packages found in the parent directory.' >&2
fi
~~~

For a split deployment, install the component packages required on each host. The UPF package includes `globex5gs-perfcheck` and the disabled trusted LAN profile. EIR equipment identity checks are optional and require separate activation in the AMF configuration. [Debian package definitions](../../debian/control) · [UPF package contents](../../debian/globex5gs-upf.install)

## Build and install from source

This example places executables under `/usr/local/bin`, configuration under `/etc/globex5gs`, and daemon logs under `/var/log/globex5gs`. Use a new build directory. Run the final command only on the approved system install target.

~~~bash
meson setup build-system --buildtype=release \
  --prefix=/usr/local --sysconfdir=/etc --localstatedir=/var
ninja -C build-system
sudo meson install -C build-system --no-rebuild
~~~

The source installer preserves existing configuration files. Service activation and network-manager reloads are separate operator steps. [Native host installation behavior](FORWARDING.md#installation-behavior)

## Stage or install privately

To inspect a system build before running `sudo meson install`, stage the already built tree. Meson places the configured absolute paths under the staging directory. Use this tree for file inspection or packaging. The executables still look for libraries at their configured install paths.

~~~bash
stage=$(mktemp -d)
DESTDIR="$stage" meson install -C build-system --no-rebuild
test -x "$stage/usr/local/bin/globex5gs-amfd"
test -s "$stage/etc/globex5gs/upf.yaml"
~~~

For an executable private install, use a separate build directory and leave the configuration and state directories relative to its private prefix. Build and install without `sudo`. The isolated test runner supplies its own MongoDB, interfaces, and test subscriber data. [Meson staging](https://mesonbuild.com/Installing.html#destdir-support) · [Lab test runner](DEVELOPMENT.md#private-mongodb-and-tests)

~~~bash
meson setup build-private --buildtype=release \
  --prefix="$HOME/.local/opt/globex5gs" --sysconfdir=etc --localstatedir=var \
  -Dinstall_host_configuration=false
ninja -C build-private
meson install -C build-private --no-rebuild
"$HOME/.local/opt/globex5gs/bin/globex5gs-amfd" -v
~~~

## Configure the core before first start

### Check MongoDB and site settings

Start the intended database before the core. On a lab host where the vendor's local MongoDB service is already configured, use the following. The ping should return `1`. For an authenticated or remote database, use your site's approved connection and secret handling.

~~~bash
sudo systemctl start mongod.service
mongosh --quiet 'mongodb://127.0.0.1/globex5gs' --eval 'db.runCommand({ping: 1}).ok'
~~~

The default database name is `globex5gs`. Set the top-level `db_uri` in the database consumers you use. For 5G SA these include `udr.yaml` and `pcf.yaml`. For EPC they include `hss.yaml` and `pcrf.yaml`. Set `eir.yaml` if EIR is enabled. Use the same database target in the WebUI or subscriber CLI when provisioning.

| Review under `/etc/globex5gs/` | What to set |
| --- | --- |
| `amf.yaml` | Set `amf.ngap.server` to an address reachable by the lab gNB. Match the PLMN, TAC, and supported slices under `guami`, `tai`, and `plmn_support`. |
| `mme.yaml` and `sgwu.yaml` | For EPC, set `mme.s1ap.server` and `sgwu.gtpu.server` to addresses reachable by the lab eNB. Match the eNB's PLMN and TAC. |
| `smf.yaml` and `upf.yaml` | Align the SMF pool, UPF session prefixes and gateways, and TUN addresses. Set `upf.gtpu.server` to an address reachable by the lab gNB for N3. Match the SMF PFCP peer to the UPF PFCP listener on the core network. |
| Subscriber provisioning | Match the subscriber's network, allowed DNN or APN, slices and IP session types to the core and lab UE. Keep subscriber credentials private and use site-specific certificates and keys when exposing services beyond the isolated lab. |

Default NGAP and GTP-U listeners are on loopback. Set the radio-facing addresses for the lab topology and keep internal SBI, PFCP, database and metrics endpoints on their intended interfaces. For routed UE traffic, configure LAN return routes to the UE prefixes through the UPF host and allow the intended forwarding in site policy. NAT and external gateway configuration are site-managed. [Network defaults and YAML examples](NETWORK-DEFAULTS.md) · [AMF template](../../configs/globex5gs/amf.yaml.in) · [UPF template](../../configs/globex5gs/upf.yaml.in)

### Check the TUN and forwarding

On a system install, reload the systemd unit definitions. Reload networkd only if it already manages the host's network. With another network manager, provision the persistent TUN through that manager and give the `globex5gs` service user and group access. [Manual TUN setup and forwarding overrides](FORWARDING.md#systems-that-use-another-network-manager)

~~~bash
sudo systemctl daemon-reload
# Run this only on a host already managed by systemd-networkd.
sudo networkctl reload
~~~

~~~bash
test -c /dev/net/tun
getent passwd globex5gs
systemctl list-unit-files 'globex5gs-*.service'
ip -brief address show dev glbxtun
ip tuntap show dev glbxtun
ip -details link show dev glbxtun
sysctl net.ipv4.ip_forward net.ipv6.conf.all.forwarding
~~~

| Setting | Fresh-install default |
| --- | --- |
| TUN and IPv4 gateway | `glbxtun`, `10.30.100.1/22` |
| UE IPv4 pool and dynamic range | `10.30.100.0/22` (`255.255.252.0`), `10.30.100.2`–`10.30.103.254` |
| UE IPv6 prefix and gateway | `2001:db8:cafe::/48`, `2001:db8:cafe::1/48`, for documentation and lab use |
| UE DNS in preference order | `10.20.100.6`, `10.20.100.7`. Add reachable IPv6 resolvers to `smf.dns` for IPv6-only clients. |
| TUN MTU from networkd | `1400` |
| IPv4 and IPv6 forwarding | Both read `1` when the host accepts the installer defaults. |

Match the device, addresses and routes to the site YAML if you changed the defaults. Use an assigned IPv6 prefix for a routed deployment. Align the SMF and TUN MTUs with the path budget before changing the default. [Address allocation](NETWORK-DEFAULTS.md) · [MTU budgeting](KERNEL-TUNING.md#mtu-budgeting)

## Start and verify services

For an all-in-one 5G SA lab with the shipped SCP topology, start NRF and SCP first. Check their journals or daemon logs for successful startup before starting the other functions. Use only the units assigned to each host in a split deployment.

~~~bash
sudo systemctl start globex5gs-nrfd.service
sudo systemctl start globex5gs-scpd.service
sudo journalctl -b -u globex5gs-nrfd.service -u globex5gs-scpd.service -n 30 --no-pager
~~~

~~~bash
sudo systemctl start globex5gs-{udrd,udmd,ausfd,pcfd,nssfd,bsfd}.service
sudo systemctl start globex5gs-{upfd,smfd}.service
sudo systemctl start globex5gs-amfd.service
sudo journalctl -b -u globex5gs-smfd.service -u globex5gs-upfd.service -u globex5gs-amfd.service -n 80 --no-pager
ss -HlnA sctp 'sport = :38412'
ss -Hlun 'sport = :2152 or sport = :8805'
~~~

Check SMF–UPF PFCP association and AMF readiness before connecting the lab gNB. If the journal shows only service lifecycle messages, review the daemon logs under `/var/log/globex5gs/`.

For a co-located EPC lab, start the EPC units below. On a combined host, SMF and UPF serve both stacks. Check the Diameter and PFCP peer associations before connecting the lab eNB.

~~~bash
sudo systemctl start globex5gs-{hssd,pcrfd,sgwud,upfd}.service
sudo systemctl start globex5gs-{sgwcd,smfd}.service
sudo systemctl start globex5gs-mmed.service
ss -HlnA sctp 'sport = :36412'
~~~

Complete a lab registration or attach, establish an IP session, and check the assigned address, reachability, and DNS from the UE. Enable the verified units for boot with `systemctl enable UNIT`. [Registration and attach tests](TESTING.md)

| Symptom | Where to check |
| --- | --- |
| Service exits or binds the wrong address | Inspect `systemctl status UNIT`, `journalctl -b -u UNIT`, and the corresponding daemon log. Check the unit's configuration path and local bind address. |
| UPF cannot open the TUN | Check `/dev/net/tun`, the device name and owner, and how the network manager created it. Native mode requires a multiqueue IP TUN. |
| Native UPF fails during fixed steering setup | Check that the lab service can load the TUN steering program. The default unit does not grant `CAP_BPF`. [Native UPF requirements](UPF-V2-DEPLOYMENT.md#requirements) |
| UE connects and cannot reach the LAN | Check the UE allocation, TUN subnet and MTU, effective forwarding, site firewall, and LAN return routes. Verify DNS from the UE separately. |
| Address or port already in use | Identify the current listener with `ss` before starting another core. Both projects use overlapping default bind addresses. |

### Optional trusted LAN and UPF performance settings

The Linux trusted LAN service ships disabled. Configure the approved site interfaces, prefixes, firewall backend and matching UPF DNN/TUN. Set up return routes on the lab LAN. The native helper needs Python 3.10 or later, PyYAML, and the site's nftables or iptables tools. The command below uses the system source install path. For DEBs, use the helper path reported by `systemctl cat globex5gs-trusted-land.service`. [Trusted LAN deployment and rollback](MULTICAST.md#configure-an-isolated-trusted-lan) · [Linux firewall integration](TRUSTED-LAN-LINUX.md)

~~~bash
sudo python3 /usr/local/lib/globex5gs/trusted-lan/relay.py \
  /etc/globex5gs/trusted-lan.yaml --upf-config /etc/globex5gs/upf.yaml --check
~~~

Continue only when the helper reports `EasyCore-gOpen5GS trusted LAN configuration is valid.`. Restart the UPF to apply the matching configuration, then start the relay with `sudo systemctl enable --now globex5gs-trusted-land.service`.

The UPF uses `backend: socket` by default, with optional GTP-U batching on Linux. Use `globex5gs-perfcheck --tun glbxtun` for read-only diagnostics. [Socket profiles](KERNEL-TUNING.md#socket-backend-profiles)

For the experimental Linux native backend, provision a dedicated multiqueue IP TUN and one GTP-U listener before setting `upf.performance.backend: native`. Use up to 32 workers. The shipped networkd definition creates a single-queue TUN, and the shipped service unit does not grant the capability used for fixed steering. Follow the lab guide for setup, verification and rollback. [Native UPF lab deployment](UPF-V2-DEPLOYMENT.md) · [Validation and limits](UPF-V2-PERFORMANCE.md)

## Optional WebUI

The WebUI has a separate native systemd installer. Install Node.js and npm in the system `PATH` with support for the checkout's lockfile. For the default local database, make sure MongoDB and `mongosh` are available before running the installer. For a custom database, first create a private, root-owned `/etc/globex5gs/webui.env` with `DB_URI` so the installer skips default database initialization. Initialize the intended database with the repository's bootstrap script using your approved MongoDB authentication method. [Installer](../../docs/assets/webui/install) · [Database bootstrap](../../docs/assets/webui/mongo-init.js)

~~~bash
sudo sh docs/assets/webui/install
sudo systemctl start globex5gs-webui.service
sudo journalctl -b -u globex5gs-webui.service -n 40 --no-pager
~~~

The default URL is `http://127.0.0.1:9999`. Change the initial administrator password while access is still local. Use `/etc/globex5gs/webui.env` for operator settings such as `DB_URI`, `HOSTNAME`, and `PORT`. Keep the generated WebUI secret state under `/var/lib/globex5gs/webui/` private. Enable the service at boot after verifying sign-in. The installer preserves the unit and environment file on upgrade and restarts a previously running WebUI. [WebUI server defaults](../../webui/server/index.js)

## Upgrade, migrate, or remove

| Item | Installed location or command |
| --- | --- |
| Configuration, TLS and home-network keys | `/etc/globex5gs/`, with `tls/` and `hnet/` subdirectories |
| freeDiameter configuration | `/etc/globex5gs/freeDiameter/` |
| Executables and logs | `globex5gs-amfd -v`, `globex5gs-dbctl help`, and `/var/log/globex5gs/` |
| Private core libraries | `/usr/local/lib/globex5gs/` for the system source example, `/usr/lib/<multiarch>/globex5gs/` for DEBs |
| WebUI app, operator settings, and retained state | `/usr/lib/node_modules/globex5gs/`, `/etc/globex5gs/webui.env`, and `/var/lib/globex5gs/webui/` |

Before upgrading, record the installed revision and enabled services, back up private configuration and the database, and compare new templates to the existing site configuration. Source reinstall preserves existing configs, and the package manager handles DEB conffiles. Review configuration prompts and restart affected services in an approved window. Recheck the TUN, session establishment, and routed traffic. [Package reinstall validation](PHASE-0.5.md#core-build-and-installation-evidence)

For a migration from Open5GS, copy the required site settings to the new configuration and migrate subscriber data through a planned database export and restore. Keep separate database names, service credentials, PLMNs, UE prefixes, and RAN associations. For cores sharing a host, separate bind addresses for SBI, metrics, Diameter, NGAP, S1AP, PFCP, GTP-U, and WebUI, or use separate network namespaces or VMs. The legacy `Open5GS` Python import is a compatibility alias for `EasyCore-gOpen5GS`.

For removal, stop the EasyCore-gOpen5GS services you enabled, including the trusted LAN service if in use. Remove the applicable component packages along with the metapackage. Review purge separately because it can delete administrator configuration and logs. For a source install, use the installation paths and host-integration records to identify files to remove. Coordinate removing the forwarding policy and restoring live settings with the host operator. `sudo sh docs/assets/webui/uninstall` removes the WebUI app and unit and retains operator configuration, secrets, and MongoDB contents. [Forwarding rollback](FORWARDING.md#verify-on-the-intended-lab-machine) · [WebUI uninstaller](../../docs/assets/webui/uninstall)
