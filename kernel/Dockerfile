# SPDX-License-Identifier: MIT
# Build environment for the kernel, the out-of-tree drivers and the boot image.
# Build it on an arm64 host (for example Docker on an Apple silicon Mac, or an arm64 Linux machine):
# the build runs natively, without a cross compiler.
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential bc bison flex libssl-dev libelf-dev cpio kmod python3 git ca-certificates \
    device-tree-compiler xz-utils zstd lz4 busybox-static patch && rm -rf /var/lib/apt/lists/*
WORKDIR /work
