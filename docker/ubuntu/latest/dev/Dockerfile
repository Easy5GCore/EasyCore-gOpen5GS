ARG dist=ubuntu
ARG tag=latest
ARG username=globex5gs
FROM ${username}/${dist}-${tag}-globex5gs-base

LABEL org.opencontainers.image.authors="Sukchan Lee <acetcom@gmail.com>" \
      org.opencontainers.image.vendor="Easy5GCore" \
      org.opencontainers.image.title="EasyCore-gOpen5GS" \
      org.opencontainers.image.source="https://github.com/Easy5GCore/EasyCore-gOpen5GS"

RUN apt-get update && \
    apt-get upgrade -y && \
    DEBIAN_FRONTEND=noninteractive \
    apt-get install -y --no-install-recommends \
        git-buildpackage \
        debhelper \
        devscripts \
        osc \
        dput \
        manpages-dev \
        fakeroot \
        cscope \
        vim \
        sudo \
        iputils-ping \
        net-tools && \
    apt-get clean

#RUN apt-get update && \
#    apt-get install -y software-properties-common && \
#    sudo add-apt-repository ppa:wireshark-dev/stable -y && \
#    apt-get update && \
#    DEBIAN_FRONTEND=noninteractive \
#    apt-get install -y wireshark

COPY setup.sh /root

ARG username=globex5gs
RUN useradd -m --uid=2000 ${username} && \
    echo "${username} ALL=(root) NOPASSWD:ALL" > /etc/sudoers.d/${username} && \
    chmod 0440 /etc/sudoers.d/${username}

WORKDIR /home/${username}
