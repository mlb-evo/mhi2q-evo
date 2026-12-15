# Host test environment: the C (sanitizer) and Python suites with every
# package they import. Java suites and QNX checks keep their own images
# (eclipse-temurin:8, qnx65-armv7-toolchain) and run from the host.
FROM debian:trixie-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        bash ca-certificates clang libclang-rt-dev libssl-dev libgl-dev zlib1g-dev procps file make \
        python3 python3-pip \
        python3-cryptography python3-pil \
    && rm -rf /var/lib/apt/lists/*

# Firmware emulator dependencies, pinned to the versions of
# build/host-python-deps used on macOS; pycryptodome from PyPI because the
# tests import it as Crypto (Debian ships it as Cryptodome).
RUN pip3 install --no-cache-dir --break-system-packages \
        unicorn==2.1.4 capstone==5.0.6 pycryptodome==3.23.0

# Header stand-ins: BSD/QNX <net/if_dl.h> for the interface fixtures and
# macOS <OpenGL/gl.h> for the renderer tests (no GL context is created).
COPY include/ /usr/local/include/

# AES-CTR exports of the firmware libairplay.so, which the receivers load on
# non-Apple hosts, implemented with OpenSSL.
COPY libairplay_aes.c /usr/local/src/
RUN clang -std=c99 -O2 -shared -fPIC /usr/local/src/libairplay_aes.c -lcrypto \
        -o /usr/local/lib/libairplay.so && ldconfig

# Scripts call $CC, cc, clang and c++: all are the translating wrapper.
COPY host-cc /usr/local/bin/cc
RUN chmod 755 /usr/local/bin/cc \
    && for name in clang c++ clang++; do ln -sf cc /usr/local/bin/$name; done

# Some fixtures use the macOS temporary directory path.
RUN mkdir -p /private && ln -s /tmp /private/tmp

ENV CC=cc PYTHONDONTWRITEBYTECODE=1
WORKDIR /workspace
