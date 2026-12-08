FROM debian:12
RUN apt-get update && apt-get install -yyq --no-install-recommends \
    ca-certificates g++ git make pkg-config cmake curl dbus \
    liblmdb++-dev libboost-dev libboost-log-dev libboost-regex-dev \
    libssl-dev libarchive-dev libdbus-1-dev liblzma-dev libglib2.0-dev \
    iproute2 python3 \
    && rm -rf /var/lib/apt/lists/*
ENTRYPOINT ["/src/tests/dual-stack/blackhole-test.sh"]
