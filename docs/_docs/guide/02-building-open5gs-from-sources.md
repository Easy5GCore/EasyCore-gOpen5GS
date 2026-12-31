---
title: Build EasyCore-gOpen5GS from Source
---

Use the [EasyCore-gOpen5GS development guide]({{ '/easycore/DEVELOPMENT.md' | relative_url }}) for the tested dependency list and build environment. Follow the [installation guide]({{ '/easycore/INSTALLATION.md' | relative_url }}) for Linux source installs, package paths, and service management.

EasyCore-gOpen5GS uses Meson and Ninja. The application installs as `globex5gs-*` and stores its configuration under the `globex5gs` subdirectory of the configured Meson system configuration directory. Use a project-private prefix and `-Dinstall_host_configuration=false` for development installs.

The [original Open5GS source build guide](https://open5gs.org/open5gs/docs/guide/02-building-open5gs-from-sources/) remains a reference for upstream-specific configurations and dependencies.
