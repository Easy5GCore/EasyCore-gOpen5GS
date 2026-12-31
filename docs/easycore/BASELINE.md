# Phase 0 baseline

Validated on 2026-11-26 against `78f1b0af7d79049796158e0fe1ad8147b59f8a7a`, with a clean, detached Linux checkout of the upstream fork repository `GLOBEXIndustries/Globex5GS`. The commit equals `open5gs/open5gs` `main` at the same observation. Upstream source and test code were used as shipped. [Development setup and reproduction](DEVELOPMENT.md)

## Toolchain and dependencies

The build used Ubuntu 22.04.5 LTS userland on x86-64 WSL2 `6.18.33.2-microsoft-standard-WSL2`. The C and C++ compiler was GCC `11.4.0`, GNU ld.bfd was `2.38`, and Python reported `3.10.12`. Meson `0.61.2` found Ninja `1.10.1`. The core declares version `2.8.0` and `gnu89` C by default. Versions below are the observed Jammy package versions unless marked otherwise. The package TSV is retained outside Git under `~/globex5gs-phase0/logs/`.

| Component | Version |
| --- | --- |
| `build-essential` | `12.9ubuntu3` |
| `gcc` metapackage | `4:11.2.0-1ubuntu1` |
| `gcc-11`, `g++-11`, `libasan6` | `11.4.0-1ubuntu1~22.04.3` |
| `libubsan1` | `12.3.0-1ubuntu1~22.04.3` |
| `clang-14` | `1:14.0.0-1ubuntu1.1` |
| `clang-tidy` | `1:14.0-55~exp2` |
| `cppcheck` | `2.7-1` |
| `gdb` | `12.1-0ubuntu1~22.04.2` |
| `valgrind` | `1:3.18.1-1ubuntu2` |
| `git` | `1:2.34.1-1ubuntu1.18` |
| `meson`, `ninja-build` | `0.61.2-1`, `1.10.1-1` |
| `cmake`, `pkg-config` | `3.22.1-1ubuntu1.22.04.2`, `0.29.2-1ubuntu3` |
| `curl`, `gnupg`, `util-linux` | `7.81.0-1ubuntu1.30`, `2.2.27-3ubuntu2.5`, `2.37.2-4ubuntu3.6` |
| `python3`, `python3-pip` | `3.10.6-1~22.04.1`, `22.0.2+dfsg-1ubuntu0.7` |
| `python3-setuptools`, `python3-wheel` | `59.6.0-1.2ubuntu0.22.04.3`, `0.37.1-2ubuntu0.22.04.1` |
| `flex`, `bison` | `2.6.4-8build2`, `2:3.8.2+dfsg-1ubuntu0.22.04.1` |
| `libsctp-dev`, `lksctp-tools` | `1.0.19+dfsg-1build1` |
| `libmongoc-dev`, `libbson-dev` | `1.21.0-1build1` |
| MongoDB Community `mongod` | Vendor Jammy package `8.0.38`, binary Git ID `b2f7afe3a6838999fd375c7a7ea678189f795568` |
| `libssl-dev`, `libgnutls28-dev`, `libgcrypt20-dev` | `3.0.2-0ubuntu1.30`, `3.7.3-4ubuntu1.9`, `1.9.4-3ubuntu3.3` |
| `libidn11-dev`, `libyaml-dev` | `1.38-4ubuntu1.1`, `0.2.2-1build2` |
| `libnghttp2-dev`, `libmicrohttpd-dev` | `1.43.0-1ubuntu0.4`, `0.9.75-3ubuntu1` |
| `libcurl4-gnutls-dev`, `libc-ares-dev` | `7.81.0-1ubuntu1.30`, `1.18.1-1ubuntu0.22.04.4` |
| `libtins-dev`, `libtalloc-dev`, `libwrap0` | `4.0-1build2`, `2.3.3-2build1`, `7.6.q-31build2` |
| `iproute2`, `iputils-ping`, `ethtool` | `5.15.0-1ubuntu2.2`, `3:20211215-1ubuntu0.1`, `1:5.16-1ubuntu0.2` |
| `tcpdump`, `tshark` | `4.99.1-3ubuntu0.2`, `3.6.2-2` |
| `dnsmasq-base`, `isc-dhcp-client` | `2.91-0ubuntu0.22.04.2`, `4.4.1-2.3ubuntu2.4` |
| freeDiameter Meson wrap | `539ca5f2ded19413b756544ef8538755e9792877` from `r1.5.0` |
| prometheus-client-c Meson wrap | `a58ba25bf87a9b1b7c6be4e6f4c62047d620f402` from `open5gs` |

Clang, Clang-Tidy, Cppcheck, GDB and Valgrind are available for subsequent analysis. The baseline compilation and sanitizer runs use GCC. Linux Node.js and npm were outside this core baseline.

## Build results

Each Meson setup generated a native Ninja tree and each initial Ninja build completed 4,723 steps. Timings are wall-clock observations with partially concurrent jobs. The first setup also fetched the two wraps.

| Build | Compiler options | Setup | Initial Ninja build | Compiler diagnostics |
| --- | --- | --- | --- | --- |
| Debug | `--buildtype=debug`, GCC/G++, `-j12` | 3m 36.049s | 2m 54.535s | 0 warnings |
| Release | `--buildtype=release`, GCC/G++, `-j7` | 13.405s | 4m 5.581s | 0 warnings |
| ASan/UBSan | `--buildtype=debug -Db_sanitize=address,undefined`, frame pointers, GCC/G++, `-j5` | 13.407s | 5m 27.320s | 115 instances of the same `-Wunused-function` warning for `ASN_DEBUG` in `lib/asn1c/common/asn_internal.h:100` |

Meson reported inherited warnings for explicit `-Wextra` and freeDiameter's `-Werror`, and for the declared Meson minimum `0.43.0` versus `ExternalProgram.full_path` usage from `0.55.0`. The prefix rebuilds emitted no debug or release compiler warnings and repeated the same `ASN_DEBUG` warning 109 times in the sanitizer build.

The first build commands resolved their isolated prefix under the Windows checkout's ignored `install/` path. The prefixes were then set explicitly to `~/globex5gs-phase0/install/{debug,release,sanitize}` on ext4 and Ninja regenerated the affected targets. The debug rebuild took 3m 7.892s, release took 4m 8.997s and the sanitizer rebuild under contention took 20m 42.778s. The debug install took 7.782s. Its installed AMF, SMF and UPF binaries each returned `Open5GS v2.8.0` with `-v`. The installation was a private staging operation.

## Test environment corrections

- An early shared-namespace debug run passed 9 of 25 entries in 46.089s. The 512 MiB MongoDB tmpfs left about 312 MiB after journal allocation. MongoDB 8.0.38 declined to create the EIR index against a 500 MiB free-space minimum. A 2 GiB mount corrected the space check.
- Follow-up bulk runs shared one test network namespace per build flavor and overlapped with compilation. Failed cases could leave network-function processes alive until the flavor run ended. Later tests then encountered Diameter and SBI bind collisions. WSL2 load exceeded 60 on 16 visible CPUs and available RAM fell below 1 GiB. The inherited harness has fixed 3-second 5GC and 5-second combined startup waits. One release EIR case passed its attach assertions and aborted on a thread join during teardown. Several tests aborted after SCTP connection refusal. The log and workload observations support a startup or teardown timing contribution, with individual failures recorded separately from the cascade.
- The final runner executes the same Meson cases sequentially, with a fresh network, mount, PID namespace and MongoDB for each entry. This contains any remaining descendants when one case exits. The regular kernel and system security configuration were retained during all runs.

In the bulk runs with the corrected database mount, debug recorded 9 passes and 16 failures in 12m 32.610s. Release recorded 8 passes, 16 failures and 1 timeout in 7m 32.323s. These are historical results from the shared-namespace runs and include follow-on failures. The earlier debug `eir-4g` entry passed, exercising an EPC attach case. The separately named `attach` and `registration` runs are recorded with the per-test evidence below.

A line-buffered `registration` retry still returned SCTP connection refused at `127.0.0.5:38412` in 4.08s. The follow-up with informational logs showed other network functions initializing during the fixed startup interval. A standalone AMF probe with the same debug tree and generated `sample.yaml` opened that loopback SCTP listener by the first one-second poll. A separate `strace` run confirmed that the registration harness launched the AMF and that, under tracing, AMF SBI and metrics socket binds occurred about 24 seconds after launch and after the test process had aborted. Tracing adds overhead to that timing observation.

A test-only GDB wait at the first `testngap_client()` call reproduced the refusal with a 6-second pause and passed the full debug `registration` entry with a 30-second pause. Meson measured 59.46s for the passing diagnostic. The same source, build and test binary were used, with address-space randomization retained. The pass links the stock failure to test startup readiness on this workstation. [Diagnostic reproduction](DEVELOPMENT.md#reproduce-the-registration-startup-diagnostic)

## Per-test results

The debug run executed all 25 Meson entries with per-entry isolation. It passed 14 and failed 11, with no Meson timeouts. The sum of the reported test durations was 214.93s. Passing entries were `core`, `crypt`, `sctp`, `unit`, `eir-fsm`, `ausf-unit`, `udm-unit`, `upf-unit`, `attach`, `dns`, `volte`, `csfb`, `310014`, and `non3gpp`. The 11 failures were `eir-4g`, `eir-5g`, `eir-s13`, `eir-n5g`, `registration`, `vonr`, `slice`, `handover-epc`, `handover-5gc`, `transfer`, and `transfer-error`. Debug `attach` completed in 17.35s. Debug `registration` aborted in 4.71s after the NGAP SCTP connection refusal. The debug EIR attach entry passed in an earlier run and aborted on a packet buffer assertion in the isolated rerun.

The release run passed 13 and failed 12 of 25 entries, with no Meson timeouts. The sum of the reported test durations was 193.16s. The failed set matched the debug run plus `310014`. Release `attach` passed in 26.51s and `registration` failed in 4.66s.

The full ASan/UBSan run passed 8 and failed 17 of 25 entries, with no Meson timeouts. The eight unit and focused entries passed and all 17 integration entries failed. The sum of the reported test durations was 302.47s. `attach` failed in 8.93s and `registration` failed in 5.67s. A separate sanitizer unit run also passed all eight. Its measured entry times were 14.55s for `core`, 0.58s for `crypt`, 0.16s for `sctp`, 6.27s for `unit`, 1.93s for `eir-fsm`, 0.71s for `ausf-unit`, 1.38s for `udm-unit`, and 0.23s for `upf-unit`.

The instrumented integration logs show a UBSan null `struct fd_peer` member access at `subprojects/freeDiameter/libfdcore/hooks.c:318` and a signed left shift that cannot be represented in `int` at [`lib/asn1c/util/conv.c:103`](../../lib/asn1c/util/conv.c#L103). Several integration subprocesses also hit an internal GCC AddressSanitizer stack-frame check in `asan_thread.cpp:367`. These diagnostics occurred on the Open5GS and freeDiameter commits and GCC runtime version listed above. The AddressSanitizer runtime-check cause remains open.

Private runner transcripts are under `~/globex5gs-phase0/logs/build-*.tests.*/meson-output.log`. The emitted filename in each transcript points to the corresponding full Meson log and JSON record in `build-*/meson-logs/`. Preserve the stock outcomes as regression evidence. Reproduce the stock 5G integration and sanitizer results on a dedicated Linux environment before making these jobs required CI gates.
