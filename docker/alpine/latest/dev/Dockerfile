ARG dist=alpine
ARG tag=latest
ARG username=easycore
FROM ${username}/${dist}-${tag}-easycore-base

LABEL org.opencontainers.image.authors="Sukchan Lee <acetcom@gmail.com>" \
      org.opencontainers.image.vendor="Easy5GCore" \
      org.opencontainers.image.title="EasyCore-gOpen5GS" \
      org.opencontainers.image.source="https://github.com/Easy5GCore/EasyCore-gOpen5GS"

COPY setup.sh /root

RUN apk update && \
    apk add --no-cache \
        vim \
        sudo

ARG username=easycore
RUN adduser -D -u 2000 "${username}" && \
    echo "${username} ALL=(root) NOPASSWD:ALL" > /etc/sudoers.d/${username} && \
    chmod 0440 /etc/sudoers.d/${username}

WORKDIR /home/${username}
