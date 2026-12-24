FROM ubuntu:24.04 AS build

ARG BUILD_JOBS=2

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       ca-certificates cmake g++ libboost-dev libboost-system-dev libssl-dev \
       libsqlite3-dev ninja-build \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /source
COPY server/ /source/server/
COPY protocol/cpp/ /source/protocol/cpp/
RUN cmake -S /source/server -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    && cmake --build /build --parallel ${BUILD_JOBS} \
    && ctest --test-dir /build --output-on-failure

FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       ca-certificates libboost-system1.83.0 libsqlite3-0 libssl3t64 \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --gid 10001 remote-server \
    && useradd --uid 10001 --gid 10001 --no-create-home --shell /usr/sbin/nologin remote-server

COPY --from=build /build/pladesk-server /usr/local/bin/pladesk-server

USER 10001:10001
ENV REMOTE_SERVER_BIND=0.0.0.0 \
    REMOTE_SERVER_PORT=8080 \
    REMOTE_SERVER_DATA_DIR=/var/lib/remote-server
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/pladesk-server"]
CMD ["serve"]
