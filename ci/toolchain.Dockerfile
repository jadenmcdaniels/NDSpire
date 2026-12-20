# The CI toolchain image (.github/workflows/toolchain-image.yml builds it, ci.yml runs in it):
# Ubuntu 24.04, the Ndless SDK at a pinned commit with its arm-none-eabi GCC (build_toolchain.sh: GCC 14.2.0,
# binutils 2.44, newlib 4.5.0; the GCC the committed pgo/ profile was written by), and Ubuntu 26.04's qemu-arm 10.2
# (static, the same qemu the unit suites are run with by hand). Bump IMAGE_TAG in ci.yml with any change here.
FROM ubuntu:26.04 AS qemu
RUN apt-get update && apt-get install -y --no-install-recommends qemu-user && cp "$(readlink -f /usr/bin/qemu-arm)" /qemu-arm

FROM ubuntu:24.04
ARG NDLESS_COMMIT=9484d8da7c7a4dde9766138c2e42e1d1e3acfcd4
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential git ca-certificates wget curl xz-utils bzip2 texinfo file \
        libgmp-dev libmpfr-dev libmpc-dev zlib1g-dev libtinfo-dev python3 python3-dev \
        libboost-program-options-dev libssl-dev pkg-config ccache \
    && rm -rf /var/lib/apt/lists/*
RUN git clone https://github.com/ndless-nspire/Ndless.git /opt/Ndless \
    && cd /opt/Ndless && git checkout "$NDLESS_COMMIT" && git submodule update --init --recursive
RUN cd /opt/Ndless/ndless-sdk/toolchain && PARALLEL="-j$(nproc)" ./build_toolchain.sh \
    && rm -rf download build build-* binutils-* gcc-* gdb-* newlib-*
ENV PATH=/opt/Ndless/ndless-sdk/toolchain/install/bin:/opt/Ndless/ndless-sdk/bin:$PATH
RUN make -C /opt/Ndless/ndless-sdk -j"$(nproc)" build-libsyscalls build-libndls build-thirdparty build-tools build-system
ENV LANG=C.UTF-8
COPY --from=qemu /qemu-arm /usr/local/bin/qemu-arm
# The PC build's gcc/g++: 14, not 24.04's default 13, which rejects C++ the tree uses (a compound-literal array in
# src/core/cpu/interp_glue.cpp); the developers' own is 15. dosfstools, mtools,
# exfatprogs and a UTF-8 locale (file names such as "Crème brûlée.exe"): the USB drive suites' FAT and exFAT images.
RUN apt-get update && apt-get install -y --no-install-recommends gcc-14 g++-14 dosfstools mtools exfatprogs && rm -rf /var/lib/apt/lists/* \
    && update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-14 100 \
    && update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-14 100
RUN gcc --version | head -1 && g++ --version | head -1 && arm-none-eabi-gcc --version | head -1 && nspire-gcc --version | head -1 && qemu-arm --version | head -1
