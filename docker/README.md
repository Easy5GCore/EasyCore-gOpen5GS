# EasyCore-gOpen5GS containers

Run these commands from `docker/` with Docker Compose and a Linux engine that supports SCTP and `/dev/net/tun`.

    docker compose build base
    docker compose build build dev webui
    docker compose run --rm test
    docker compose run --rm dev
    docker compose run --rm run
    docker compose up webui

The `run` service opens a shell after MongoDB is ready and `glbxtun` is configured. Start the desired EasyCore-gOpen5GS daemons from the shell using their `globex5gs-*d` commands. The image installs executables under `/usr/local/bin` and configurations under `/etc/globex5gs`. The development shell mounts the repository at `/mnt`. Set `DIST` and `TAG` for another base image with an existing build context, such as `DIST=debian TAG=bookworm`.

The Compose project uses its own `globex5gs` MongoDB database and volume. MongoDB stays on the Compose network. WebUI is available at `http://127.0.0.1:19999`. Set `GLOBEX5GS_WEBUI_PORT` to choose another host port. The images use the `globex5gs` namespace by default. Set `GLOBEX5GS_IMAGE_NAMESPACE` to a different lowercase namespace that is also a valid Linux account name if needed.

The runtime container sets IPv4 and IPv6 forwarding in its own network namespace. It uses `glbxtun` with `10.30.100.1/22` and `2001:db8:cafe::1/48`. UE DNS defaults to `10.20.100.6` and `10.20.100.7` through the SMF configuration. The operator manages routing between the container and other networks. The image build uses a staged install and leaves host kernel settings untouched.

The Compose lab provisions a single-queue TUN for the default socket backend. Use the separate Linux lab setup to test `backend: native` with multiqueue TUN and fixed steering. [Native UPF requirements](../docs/easycore/UPF-V2-DEPLOYMENT.md#requirements)

## Build a Debian package image

Build the EasyCore-gOpen5GS binary packages on the same Ubuntu release and architecture used by the image. Copy the `.deb` artifacts into a dedicated build context outside the source checkout, then run this command from the repository root.

    docker build -f docker/package/Dockerfile --build-arg tag=22.04 \
      -t globex5gs/globex5gs-package:jammy /path/to/globex5gs-debs

The image installs local `.deb` files and their distribution dependencies. See the [installation guide](../docs/easycore/INSTALLATION.md) for package and source builds and [development guide](../docs/easycore/DEVELOPMENT.md) for lab isolation.
