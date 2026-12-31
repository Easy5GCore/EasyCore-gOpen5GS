ARG tag=22.04
FROM ubuntu:${tag}

LABEL org.opencontainers.image.vendor="Easy5GCore" \
      org.opencontainers.image.title="EasyCore-gOpen5GS" \
      org.opencontainers.image.source="https://github.com/Easy5GCore/EasyCore-gOpen5GS"

COPY ./*.deb /tmp/easycore-packages/
RUN apt-get update && \
    apt-get install -y --no-install-recommends /tmp/easycore-packages/*.deb && \
    rm -rf /tmp/easycore-packages /var/lib/apt/lists/*

WORKDIR /root
