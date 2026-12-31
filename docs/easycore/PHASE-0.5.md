# Phase 0.5 validation record

Phase 0.5 work is on `feature/rebranding-and-network-defaults` at the Phase 0 base `78f1b0af7d79049796158e0fe1ad8147b59f8a7a`. The Windows review worktree carries the pending changes. Validation used a separate Ubuntu 22.04.5 WSL2 ext4 source snapshot in `~/globex5gs-phase05`. The Phase 0 source and test records remain available for comparison. [Phase 0 baseline](BASELINE.md)

## Review groups

| Group | Main changes |
| --- | --- |
| Product identity | Meson and daemon targets under `src/`, runtime banners, YAML and service paths under `configs/`, `misc/db`, `webui/`, `debian/`, Docker, Actions and documentation site metadata |
| UE defaults | SMF, UPF and lab templates, test clients and fixtures, and the canonical address and DNS documentation |
| Installation | `configs/sysctl/`, generated systemd and networkd units, `misc/install-config.py`, private library paths, Debian maintainer scripts, and the native WebUI installer and uninstaller |
| Documentation and validation | `AGENTS.md`, `docs/easycore/`, maintained administrator entry points, and focused allocator, EPS and 5GS tests under `tests/` |

Use `git status --short --untracked-files=all` for the complete pending file inventory. Git will identify the moved configuration and service templates as renames when the changes are staged for review.

## Core build and installation evidence

- Built with GCC/G++ 11.4.0, Meson 0.61.2 and Ninja 1.10.1. The final incremental debug build completed all 224 actions. The intermediate GNU89 loop-declaration compile failure was corrected in the new tests.
- A `DESTDIR` install produced the renamed binaries and complete `etc/globex5gs` tree, including freeDiameter config, and kept the bundled Prometheus library under `lib/globex5gs`. An unprivileged direct install in the private prefix also succeeded. Reinstall preserved an administrator edit in `smf.yaml` byte for byte.
- Installed AMF, SMF, UPF, MME and HSS reported `EasyCore-gOpen5GS v2.8.0` and resolved their shared dependencies with `LD_LIBRARY_PATH` cleared. AMF help reported the renamed command. The installed UDR initialized against `mongodb://localhost/globex5gs` in a private namespace with `DB_URI` unset. Generated network-function units passed `systemd-analyze verify`. That command reported warnings in unrelated WSL host units.
- A transient unit on WSL systemd 249 started the privately installed AMF as the build user with `PrivateNetwork=yes`. The AMF listened on SCTP `127.0.0.5:38412` in its own namespace and stopped cleanly on SIGTERM. The standalone probe had no SCP peer. It used the generated unit's executable and config paths and a temporary unit, with no vendor unit installed on the workstation. See `logs/systemd-transient-amf.log` in the Linux validation directory.
- The optimized Ubuntu 22.04 build produced 21 Debian packages at `2.8.0+globex5gs1` and 19 detached `.ddeb` artifacts. All seven package unit tests passed. The bundled Prometheus library emitted an unversioned SONAME packaging warning. Build output and the final package log are in the parent of the validation source tree.
- In a disposable Ubuntu container, the final packages installed cleanly, all 18 daemon versions were branded, and the loader resolved the private freeDiameter and Prometheus libraries. Same-version reinstall preserved an edited `smf.yaml` and an administrator's service enablement. Removal preserved the edited file and removed the package forwarding policy. Purge removed the EasyCore-gOpen5GS conffile. An `/etc/open5gs/amf.yaml` sentinel and the host forwarding values were preserved throughout. A different-version upgrade and service activation in a booted systemd VM remain untested. See `pkg-build-final2.log` and `package-container-smoke.log` under `~/globex5gs-phase05`.

## WebUI and forwarding evidence

- A Linux Node 22.23.3/npm 10.9.9 production build passed. A loopback-only network namespace with disposable MongoDB 8.0.38 then verified the branded HTML and favicon, CSRF and successful login, the `globex5gs.sid` session cookie, authenticated session retrieval and the default `globex5gs` database. Docker Compose config parsing, the Ubuntu base image build, isolated TUN and forwarding setup, and the Node 22 WebUI image with MongoDB 8.0 also passed. The inherited WebUI dependencies emitted engine, deprecation and audit notices. The container build audit reported 115 advisories. UI dependency upgrades are outside this phase's rebranding work.
- Forwarding applied immediately in an isolated namespace with administrator overrides, staging, WSL and container guards, and unrelated-key checks exercised. The actual systemd boot loader read the drop-in from both vendor directories in simulated fresh namespaces. Native unit files and networkd TUN ownership were checked in isolation. A physical VM reboot remains untested. [Forwarding checks](FORWARDING.md)

## Network regression evidence

| Stock debug run | Entries | Passed | Failed | Timed out |
| --- | ---: | ---: | ---: | ---: |
| Phase 0 baseline | 25 | 14 | 11 | 0 |
| Phase 0.5 | 25 | 10 | 13 | 2 |

Phase 0.5 passed all eight unit and focused entries, `attach` and `volte`. `upf-unit` passed the new exhaustive `/22` test through all 1,021 allocatable addresses. The test checked uniqueness and exclusion of the network, gateway and broadcast. EPC `attach` passed in 16.26s with address-range and ordered DNS assertions. The stock run failed four entries that passed in the recorded Phase 0 run. On individual stock retries, `dns`, `csfb` and `non3gpp` passed. `310014` reproduced a child-process abort before its case ran, then passed in 9.43s in an isolated diagnostic with line buffering and info-level NF logging. The stock run totals above remain the recorded suite results. See `logs/debug-test-driver.log` and `logs/debug-retry.log` in the Linux validation directory.

Stock 5G `registration` failed at the initial NGAP connection. The refreshed AMF separately started in a private namespace and opened the correct SCTP listener. An early readiness-gated diagnostic completed the IPv4v6 and IPv4-only cases and failed the IPv6-only case following NRF heartbeat and SBI request timeouts. A focused IPv6-only rerun then passed in 22.54s. A final readiness-gated run passed all three IP session cases together in 25.12s, including address allocation, ordered DNS for IPv4-capable sessions, absence of default IPv6 DNS for IPv6-only, and GTP-U tests. That diagnostic used a local wrapper to wait for the AMF NGAP listener and selected the three IP cases. Raw results and diagnostic logs are under `~/globex5gs-phase05/logs/` and `build-debug/meson-logs/`.

## Reference audit

The repository search covered product names, the old TUN and address defaults, command paths, database paths, file names, and case variants. Remaining references fall into these categories.

| Category | Examples |
| --- | --- |
| Upstream attribution | Copyright and license text, Open5GS contributor and funding links, original repository URLs, and dependency wrappers |
| Internal identifiers | `ogs_*` and `libogs*`, `OPEN5GS_VERSION`, Meson variable names, generated OpenAPI extensions, and internal regression fixtures |
| Compatibility references | Acceptance of older Open5GS peer formats, original Python import, Phase 0 runner detection, and upstream-only OSS-Fuzz and issue workflows |
| Historical references | Upstream release notes, platform and tutorial citations, original hardware reports, legacy URLs, and the unchanged Phase 0 baseline |

The maintained [installation and migration guide](INSTALLATION.md) provides the current defaults and identifies remaining listener and routing conflicts for concurrent operation. Confirm a public Debian package-maintainer contact and authorize any publication separately.
