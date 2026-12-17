#!/bin/bash
# Copyright 2026 Northern.tech AS
#
#    Licensed under the Apache License, Version 2.0 (the "License");
#    you may not use this file except in compliance with the License.
#    You may obtain a copy of the License at
#
#        http://www.apache.org/licenses/LICENSE-2.0
#
#    Unless required by applicable law or agreed to in writing, software
#    distributed under the License is distributed on an "AS IS" BASIS,
#    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#    See the License for the specific language governing permissions and
#    limitations under the License.

# Reproduces a network which announces IPv6 but does not route it: the server's name resolves to
# an IPv6 address first, connections to which are silently dropped, and to 127.0.0.1 after it.
# Then runs the HTTP client tests against it, including `BlackholedAddressFamilyEndToEnd`.
#
# From the root of the repository, with submodules checked out:
#
#   docker build -t mender-dual-stack tests/dual-stack
#   docker run --rm --cap-add NET_ADMIN \
#       --sysctl net.ipv6.conf.all.disable_ipv6=0 \
#       --sysctl net.ipv6.conf.default.disable_ipv6=0 \
#       -v "$PWD:/src" mender-dual-stack
#
# Mount a directory on /build to reuse the build between runs.

set -e

HOST=dualstack.test
BLACKHOLE=2001:db8:ffff::1
BUILD_DIR=${BUILD_DIR:-/build}

# Packets routed to a dummy interface are dropped without an answer.
ip link add dummy0 type dummy
ip link set dummy0 up
ip -6 addr add 2001:db8::2/64 dev dummy0 nodad
ip -6 route add default dev dummy0
printf "%s %s\n127.0.0.1 %s\n" "$BLACKHOLE" "$HOST" "$HOST" >> /etc/hosts

getent ahosts "$HOST"
if ! getent ahosts "$HOST" | head -n 1 | grep -q "^$BLACKHOLE "; then
    echo "$HOST does not resolve to $BLACKHOLE first" >&2
    exit 1
fi
rc=0
timeout 3 bash -c "</dev/tcp/$BLACKHOLE/8001" 2>/dev/null || rc=$?
if [ $rc -ne 124 ]; then
    echo "Connecting to $BLACKHOLE does not stall (exit code $rc)" >&2
    exit 1
fi

cmake -S /src -B "$BUILD_DIR" -D CMAKE_BUILD_TYPE=Debug
make -C "$BUILD_DIR" -j "$(nproc)" http_test

cd /src/tests/src/common/http/testdata
MENDER_TEST_BLACKHOLE_HOST=$HOST "$BUILD_DIR/tests/src/common/http_test" \
    --gtest_filter='HappyEyeballsTest.*'
