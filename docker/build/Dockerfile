ARG dist=ubuntu
ARG tag=latest
ARG username=easycore
FROM ${username}/${dist}-${tag}-easycore-base

LABEL org.opencontainers.image.authors="Sukchan Lee <acetcom@gmail.com>" \
      org.opencontainers.image.vendor="Easy5GCore" \
      org.opencontainers.image.title="EasyCore-gOpen5GS" \
      org.opencontainers.image.source="https://github.com/Easy5GCore/EasyCore-gOpen5GS"

WORKDIR /easycore
COPY docker/build/setup.sh /root
COPY ./ /easycore

RUN meson setup build --sysconfdir=/etc --localstatedir=/var -Dinstall_host_configuration=false && \
    ninja -C build && \
    DESTDIR=/tmp/easycore-stage meson install -C build && \
    cp -a /tmp/easycore-stage/. / && \
    rm -rf /tmp/easycore-stage
