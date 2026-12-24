FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates coturn \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --gid 10002 remote-turn \
    && useradd --uid 10002 --gid 10002 --no-create-home --shell /usr/sbin/nologin remote-turn \
    && install -d -m 0755 /etc/coturn

USER 10002:10002
EXPOSE 3478/tcp 3478/udp 49160-49200/udp
ENTRYPOINT ["/usr/bin/turnserver", "-c", "/etc/coturn/turnserver.conf"]
