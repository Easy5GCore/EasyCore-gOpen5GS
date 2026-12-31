# Continuous integration

The checked-in Meson workflow exercises the default socket profile. Local release validation covers the opt-in Linux native backend separately, including the 32-worker fixture. Keep these results distinct when reviewing the integration. [Local testing](TESTING.md) · [Native UPF results](UPF-V2-PERFORMANCE.md)

## Current workflows

GitHub listed all three workflow definitions as active on 2026-12-07. The repository guards below still restrict the OSS-Fuzz and stale jobs to `open5gs/open5gs`. Check the run list for the commit under review. [EasyCore-gOpen5GS workflow runs](https://github.com/Easy5GCore/EasyCore-gOpen5GS/actions)

| Workflow | Behavior in this checkout | EasyCore-gOpen5GS considerations |
| --- | --- | --- |
| [`meson-ci.yml`](../../.github/workflows/meson-ci.yml) | Push and pull request workflow. Builds and tests on `ubuntu-latest` and `macos-latest`. Linux uses `mongo:8.0` and a single-queue dual-stack `glbxtun`. macOS uses MongoDB 8.0 from Homebrew and installs loopback aliases. | Both jobs reference `actions/checkout@main` and use Meson's default build type. The workflow has no dedicated native-worker, sanitizer or packaging job. |
| [`cifuzz.yml`](../../.github/workflows/cifuzz.yml) | Push to `main` and pull request triggers. The fuzzing job requires `github.repository == 'open5gs/open5gs'`. | OSS-Fuzz project, corpus and SARIF workflow belong to upstream. Verify fork support and data handling before proposing an EasyCore-gOpen5GS job. [OSS-Fuzz CI requirements](https://google.github.io/oss-fuzz/getting-started/continuous-integration/) |
| [`stale.yml`](../../.github/workflows/stale.yml) | Daily schedule. The issue and pull request job requires `github.repository == 'open5gs/open5gs'`. | The inherited labels and stale policy are upstream-specific. |

## Proposed validation jobs

For additional jobs, validate the runner image and dependencies against [DEVELOPMENT.md](DEVELOPMENT.md) and [BASELINE.md](BASELINE.md). Record the image, compiler and resolved packages in each summary. Use a reviewed version or digest for the ephemeral MongoDB image and wait for it to accept connections. Create a separate build directory and runner-local installation prefix for each build type.

| Job | Proposed coverage |
| --- | --- |
| Debug and unit tests | Compile with `meson setup ... --buildtype=debug` and `meson compile -C ...`. Run `meson test -C ... --suite unit --print-errorlogs`. The checked-in suite covers core, crypto, SCTP and focused protocol and application tests. |
| Linux integration | Run the full Meson test selection with a disposable `glbxtun`, IPv4 and IPv6 addresses, loopback endpoints and a job-local MongoDB instance. Include EPC `attach` and 5G `registration` in the summary. Preserve the suite's serial execution requirements for shared ports and database fixtures. |
| Native Linux forwarding | On an isolated runner with multiqueue TUN and fixed steering support, run the one-session 32-worker coverage and ordering fixtures. Report kernel or capability limits separately. [Native test commands](../../tests/performance/README.md#check-the-32-worker-limit) |
| Release build | Compile independently with `--buildtype=release`, stage to a job-local prefix and run unit smoke tests. This catches optimized build and link differences before a release is prepared. |
| Memory safety | Build independently with `-Db_sanitize=address,undefined` using a compatible toolchain. Start with the unit suite and add integration when test subprocess handling and baseline findings have been verified. Include sanitizer diagnostics in the job log and track any existing findings explicitly. |
| Static analysis | Pilot Clang-Tidy with the inherited `.clang-tidy` and Meson `compile_commands.json`. Establish a baseline first, then focus regression gating on new findings in project-owned changes. Keep generated and imported code diagnostics available for triage. |
| IP PDU regression | Keep explicit IPv4, IPv6 and IPv4v6 checks in the planned matrix. Map the inherited tests to these modes before claiming coverage and add focused cases for gaps identified during Phase 1. Verify establishment, user-plane forwarding and release in the isolated lab. |
| Future build artifacts | After separate approval, stage packages or archives with build metadata, checksums, licence and applicable source and notices. Begin with short-retention artifacts from trusted jobs. Treat publishing packages and releases as a separate authorized operation. |

Use `pull_request` for incoming changes to `develop` and `main`, then run full validation on pushes to those branches once the required checks are reliable. Give normal jobs `contents: read`, disable persisted checkout credentials, pin third-party actions to verified full commit SHAs, set job timeouts and cancel superseded runs. Run privileged network setup only inside disposable test runners. Keep secrets, production RAN access and operational infrastructure out of those runners. Use synthetic fixtures and review logs before any artifact upload. [GitHub Actions security guidance](https://docs.github.com/en/actions/reference/security/secure-use)

Before requiring integration and sanitizer jobs as branch gates, reproduce the stock 5G startup results on an independent Linux runner. Retain per-test process and network isolation so an abort cannot obscure the next result. Triage the inherited freeDiameter UBSan finding and capture the dependency revision alongside any waiver or future fix. [Phase 0 baseline](BASELINE.md)

Use standard hosted runner capacity available to the public fork. Check the owner's current billing and artifact allowances before adding uploads, caches or additional runner platforms. Keep local execution as the fallback if remote CI requires new spending or infrastructure. [GitHub Actions billing](https://docs.github.com/en/billing/concepts/product-billing/github-actions)
