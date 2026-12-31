# Development environment

## Build and test the current checkout

Use a clean checkout of the target revision on the Linux filesystem. The build prerequisites and private prefix procedure are in the installation guide. Record `git rev-parse HEAD` alongside the Meson build type and test logs. Use the default socket profile for isolated EPC attach and 5G registration, then run the native worker fixture separately on Linux. The native integration was validated in the Ubuntu 22.04 lab. [Private build](INSTALLATION.md#stage-or-install-privately) · [Regression coverage](TESTING.md#current-upf-regression-coverage) · [Native lab configuration](UPF-V2-DEPLOYMENT.md)

## Phase 0 workstation

| Item | Observed environment |
| --- | --- |
| Host | Windows 11 Education x86-64, build 26200. Intel Xeon Gold 6222V, 16 cores and 16 logical processors visible. About 48 GiB RAM, with about 24 GiB free at discovery. The `C:` drive had about 7.32 TiB total and 6.12 TiB free. |
| Primary worktree | `C:\Users\imchale\Documents\ChatGPT\EasyCore-gOpen5GS`. The directory contained an empty Git repository on an unborn `main`. Phase 0 initialized it in place from the fork. |
| Linux | Existing `Ubuntu-22.04` distribution under WSL2 2.7.10, Ubuntu 22.04.5 LTS, kernel `6.18.33.2-microsoft-standard-WSL2`, 16 CPUs, 23 GiB RAM, 6 GiB swap, and about 437 GiB free on the ext4 root filesystem at discovery. |
| Baseline workspace | `/home/zoidberg/globex5gs-phase0`. The clean detached clone is in `source`. The work area contains separate build trees, private tools, installation prefixes and logs. |
| Other tooling | Ubuntu 24.04 and 26.04 and `docker-desktop` appeared as stopped WSL2 distributions. Hyper-V inventory showed one running and 40 stopped VMs. Docker 29.1.3 was reachable over the Jammy local Unix socket, but its registry credential helper could not reach its credential service. Windows already had Git, Git Credential Manager, GitHub CLI, WinGet, Chocolatey, Scoop, Python, node/npm, Meson, Ninja, CMake, GCC and Clang. |
| Privilege and connectivity | Windows session had an administrator token. Jammy supported sudo and WSL root entry. GitHub HTTPS, Ubuntu archives and MongoDB's signed APT package source were reachable. MongoDB's direct tarball endpoint returned HTTP 403. |

The run reused the existing Jammy distribution while keeping the source and test artifacts on ext4. WSL is the local development environment. Deployment host, RAN connectivity and RF testing are separate decisions.

## Phase 0.5 private build

Phase 0.5 used the Windows branch `feature/rebranding-and-network-defaults` and a separate ext4 source snapshot at `~/globex5gs-phase05/source`. The pinned upstream baseline below is available for historical comparison. Use a current EasyCore-gOpen5GS source snapshot on ext4 and set `-Dinstall_host_configuration=false` for local installs.

```sh
cd ~/globex5gs-phase05
meson setup build-debug source --buildtype=debug --prefix="$PWD/install/debug" \
  --wrap-mode=nodownload -Dinstall_host_configuration=false
ninja -C build-debug -j8
meson install -C build-debug --no-rebuild --destdir "$PWD/stage"
bash source/docs/easycore/run-baseline-tests.sh build-debug \
  "$HOME/globex5gs-phase0/tools/mongo-apt/mongodb-8.0.38/usr/bin/mongod" logs
```

The test runner detects the installed product identity from the build and derives the TUN gateway from the generated `sample.yaml`. Use the [installation guide](INSTALLATION.md) for native system installs and [network defaults](NETWORK-DEFAULTS.md) for the allocation and PCO regression coverage.

## Git and GitHub

The Windows worktree uses `origin` to fetch from and push to `https://github.com/Easy5GCore/EasyCore-gOpen5GS.git`. `upstream` fetches `https://github.com/open5gs/open5gs.git` and has `https://invalid.invalid/upstream-push-disabled` as its push URL. `remote.pushDefault` is `origin`. Fetch upstream for comparison without merging it automatically.

`main` tracks `origin/main` and contains the integrated native UPF. The local `feature/native-multithreaded-upf-v2` branch tracked `origin/multithreaded-upf` during Phase 0.8 development. The historical Linux baseline clone is detached at the exact baseline commit with an invalid origin push URL to protect it from accidental publication.

Windows Git `2.55.0.windows.2` resolved an effective name and organization-domain email via `git var GIT_AUTHOR_IDENT` and `git var GIT_COMMITTER_IDENT`. The inspected Git configuration did not define `user.name` or `user.email`. Confirm the intended public commit identity before creating the first commit. The system already had Git Credential Manager `2.8.0`, with no GitHub accounts listed during discovery.

GitHub CLI `2.96.0` was already installed. The user authorized the official browser/device login over HTTPS. `gh auth status` shows the maintainer account and secure keyring storage. Repository-local Git credential configuration resets the inherited GitHub helper list and selects `!gh auth git-credential`. The global Git helper setup was retained.

Phase 0 verified GitHub read access and a dry-run push. Use `gh auth status --hostname github.com`, `gh repo view --json viewerPermission,defaultBranchRef` and `git ls-remote --heads origin` to check current access and refs. Check workflow definitions and run results separately. [GitHub CLI authentication](https://docs.github.com/en/github-cli/github-cli/authenticating-with-github-cli) · [CI workflow coverage](CI.md)

For a fresh writable clone on Windows, use PowerShell 7 and authorize through GitHub's device page if prompted. Phase 0 used PowerShell 7.6.9.

```powershell
gh auth login --hostname github.com --git-protocol https --web --skip-ssh-key
gh auth status --hostname github.com
git clone https://github.com/Easy5GCore/EasyCore-gOpen5GS.git EasyCore-gOpen5GS
Set-Location EasyCore-gOpen5GS
git remote add upstream https://github.com/open5gs/open5gs.git
git remote set-url --push upstream https://invalid.invalid/upstream-push-disabled
git config --local remote.pushDefault origin
git config --local --add credential.https://github.com.helper ''
git config --local --add credential.https://github.com.helper '!gh auth git-credential'
git fetch origin --tags
git fetch upstream --tags
git remote set-head origin --auto
git remote set-head upstream --auto
git rev-list --left-right --count origin/main...upstream/main
git var GIT_AUTHOR_IDENT
git branch --no-track develop 78f1b0af7d79049796158e0fe1ad8147b59f8a7a
git branch --no-track feature/ethernet-pdu develop
git switch --no-track -c feature/phase0 develop
```

## Reproduce the Linux baseline

Use an Ubuntu 22.04 x86-64 environment with TUN/TAP, SCTP and privileged Linux namespaces. The working WSL entry point from Windows is `wsl -d Ubuntu-22.04`. Review [BASELINE.md](BASELINE.md) for the observed package and binary versions. The package list follows the [source build guide](../_docs/guide/02-building-open5gs-from-sources.md) and [inherited CI](../../.github/workflows/meson-ci.yml), with compiler, packet and network diagnostics added for the lab.

```bash
sudo apt-get update
sudo apt-get install --no-install-recommends build-essential git cmake pkg-config \
  python3 python3-pip python3-setuptools python3-wheel meson ninja-build flex bison \
  libsctp-dev libgnutls28-dev libgcrypt20-dev libssl-dev libidn11-dev \
  libmongoc-dev libbson-dev libyaml-dev libnghttp2-dev libmicrohttpd-dev \
  libcurl4-gnutls-dev libtins-dev libtalloc-dev libc-ares-dev \
  clang clang-tidy cppcheck gdb valgrind iproute2 iputils-ping \
  lksctp-tools tcpdump tshark dnsmasq-base isc-dhcp-client ethtool curl gnupg

umask 077
export PHASE0_ROOT="$HOME/globex5gs-phase0"
mkdir -p "$PHASE0_ROOT"/{logs,tools}
cd "$PHASE0_ROOT"
git clone --no-checkout https://github.com/Easy5GCore/EasyCore-gOpen5GS.git source
git -C source remote set-url --push origin https://invalid.invalid/baseline-read-only
git -C source checkout --detach 78f1b0af7d79049796158e0fe1ad8147b59f8a7a
git -C source status --porcelain
```

Jammy's package transaction hit a pre-existing `/etc/environment` entry incompatible with the `install-info` post-install trigger's POSIX shell. After verifying this specific cause, Phase 0 finished package configuration with `sudo unshare --mount --propagation private -- sh -c 'mount --bind /dev/null /etc/environment && dpkg --configure -a && dpkg --audit'`. The temporary mount existed only in the subprocess namespace. The existing file was preserved, and `dpkg --audit` cleared. Native Linux Node.js and npm were unnecessary for Meson and the cellular core tests. The Windows Node.js installation was already present. The WebUI build was outside the baseline.

The inherited Meson wraps reference moving branches. The first Phase 0 setup resolved the following revisions. To repeat with the recorded dependency commits, seed the two wraps before setup. Jammy supplies libtins 4.0 and kernel SCTP, so the libtins and usrsctp wraps were unused.

```bash
git clone https://github.com/open5gs/freeDiameter.git source/subprojects/freeDiameter
git -C source/subprojects/freeDiameter checkout --detach 539ca5f2ded19413b756544ef8538755e9792877
git clone https://github.com/open5gs/prometheus-client-c.git source/subprojects/prometheus-client-c
git -C source/subprojects/prometheus-client-c checkout --detach a58ba25bf87a9b1b7c6be4e6f4c62047d620f402

export CC=gcc CXX=g++
meson setup build-debug source --buildtype=debug \
  --wrap-mode=nodownload --prefix="$PHASE0_ROOT/install/debug"
meson setup build-release source --buildtype=release \
  --wrap-mode=nodownload --prefix="$PHASE0_ROOT/install/release"
meson setup build-sanitize source --buildtype=debug \
  --wrap-mode=nodownload --prefix="$PHASE0_ROOT/install/sanitize" \
  -Db_sanitize=address,undefined -Dc_args=-fno-omit-frame-pointer \
  -Dcpp_args=-fno-omit-frame-pointer
ninja -C build-debug -j12
ninja -C build-release -j7
ninja -C build-sanitize -j5
meson install -C build-debug --no-rebuild
```

## Private MongoDB and tests

The checkout's build guide and macOS CI use MongoDB Community 8.0. Phase 0 extracted the vendor's Jammy package for `8.0.38` to a private tools directory. Ubuntu's C driver and BSON libraries supply the compile-time dependencies. Package fingerprint and SHA-256 below match the verified MongoDB 8.0 release signing key and the package entry in the signed APT index. The extracted server remains outside the system package database and systemd. [MongoDB 8.0 package documentation](https://www.mongodb.com/docs/v8.0/tutorial/install-mongodb-on-ubuntu/)

```bash
mkdir -p "$PHASE0_ROOT/tools/mongo-apt"
cd "$PHASE0_ROOT/tools/mongo-apt"
repo=https://repo.mongodb.org/apt/ubuntu/dists/jammy/mongodb-org/8.0
index=multiverse/binary-amd64/Packages.gz
package=mongodb-org-server_8.0.38_amd64.deb
digest=9cf888f49a0025c07b166aa9afbfe115165e90313c50428af71b636c39aa6801
curl -fsSLo server-8.0.asc https://pgp.mongodb.com/server-8.0.asc
gpg --batch --with-colons --show-keys server-8.0.asc |
  grep -q '^fpr:::::::::4B0752C1BCA238C0B4EE14DC41DE058A4E7DCA05:$' || exit 1
gpg --dearmor --output server-8.0.gpg server-8.0.asc
curl -fsSLo InRelease "$repo/InRelease"
gpgv --keyring "$PWD/server-8.0.gpg" --output Release InRelease || exit 1
curl -fsSLo Packages.gz "$repo/$index"
awk -v path="$index" '/^SHA256:/{sha=1;next} /^[^ ]/{sha=0} sha && $3==path {print $1 "  Packages.gz"}' \
  Release | sha256sum -c - || exit 1
gzip -dc Packages.gz | awk -v name="$package" -v digest="$digest" '
  BEGIN { RS=""; FS="\n" }
  index($0, "/" name "\n") && index($0, "SHA256: " digest "\n") { found=1 }
  END { exit !found }' || exit 1
curl -fsSLo "$package" "$repo/multiverse/binary-amd64/$package"
printf '%s  %s\n' "$digest" "$package" | sha256sum -c - || exit 1
dpkg-deb -x "$package" mongodb-8.0.38
export PHASE0_MONGOD="$PWD/mongodb-8.0.38/usr/bin/mongod"
"$PHASE0_MONGOD" --version
```

Use the runner from the Phase 0 worktree as the Linux build user. Run one build flavor at a time without concurrent builds. The runner lists the native Meson tests and uses `sudo unshare` to give each entry a fresh database, TUN interface, and private network, mount and PID namespaces. This also removes network-function child processes if a test aborts. The 2 GiB tmpfs cap gives MongoDB room to allocate its journal and retain the minimum 500 MiB free for EIR index builds. The test harness provisions shipped synthetic subscriber fixtures when needed. Mongod binds to namespace loopback only. Tests and MongoDB run as the unprivileged build user. Logs remain under the private `logs` directory and each build's `meson-logs`. The tmpfs database and network devices are removed with the namespace.

```bash
runner=/absolute/path/to/current/EasyCore-gOpen5GS/docs/easycore/run-baseline-tests.sh
for flavor in debug release sanitize; do
  bash "$runner" "$PHASE0_ROOT/build-$flavor" "$PHASE0_MONGOD" "$PHASE0_ROOT/logs"
done
```

Add `attach registration` after the log directory to run those suites alone. [TESTING.md](TESTING.md) reproduces the separate bridge, TAP, VLAN, DHCP, SCTP and capture probe. Keep any future lab configs, subscriber data and real captures outside the checkout. Use the ignored `.globex5gs-local/` directory for local scratch only when required.

### Reproduce the registration startup diagnostic

Phase 0 used the stock debug `registration` entry with a diagnostic pause at its first call to `testngap_client()`. Keep the regular Meson result for comparison. Save the wrapper and a scratch copy of the runner in the private tools directory.

```bash
wrapper="$PHASE0_ROOT/tools/registration-gdb30-wrapper"
cat > "$wrapper" <<'WRAPPER'
#!/usr/bin/env bash
exec gdb -q -batch --return-child-result \
  -ex 'set disable-randomization off' \
  -ex 'tbreak testngap_client' -ex run -ex 'shell sleep 30' \
  -ex continue --args "$@"
WRAPPER
chmod u+x "$wrapper"
diagnostic="$PHASE0_ROOT/tools/diagnostic-gdb30-runner.sh"
sed "s|--logbase |--wrapper $wrapper --logbase |" "$runner" > "$diagnostic"
bash "$diagnostic" "$PHASE0_ROOT/build-debug" "$PHASE0_MONGOD" \
  "$PHASE0_ROOT/logs" registration
```
