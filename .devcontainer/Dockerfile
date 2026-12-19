# Default to latest Ubuntu LTS.
# (See https://hub.docker.com/r/microsoft/devcontainers-base)
ARG VARIANT="ubuntu"
ARG PLATFORM="linux/amd64"
FROM --platform=${PLATFORM} mcr.microsoft.com/devcontainers/base:${VARIANT}

# Keep costly, stable installations before smaller or frequently edited inputs.
# Download, install and clean each temporary source tree in one layer.
# Declare tool versions at first use to avoid invalidating unrelated earlier layers.

# Efinity software requires a free license from Efinix. Please do the right thing.
#
#   1. Create an account on the Efinix website.
#   2. Log in to your account.
#   3. Navigate to the Efinity page to request your free license.
#      (See: https://www.efinixinc.com/support/)
#
# From https://www.efinixinc.com/support/
ARG EFINITY_MAJOR_MINOR="2025.2"
ARG EFINITY_PATCH="288.2.10"
ARG EFINITY_ARCHIVE="efinity-${EFINITY_MAJOR_MINOR}.${EFINITY_PATCH}-linux-x64.tar.bz2"
RUN wget "https://www.efinixinc.com/dl/${EFINITY_ARCHIVE}" -P /tmp && \
    tar -xjvf "/tmp/${EFINITY_ARCHIVE}" -C /opt && \
    rm -f "/tmp/${EFINITY_ARCHIVE}" && \
    chmod +x /opt/efinity/${EFINITY_MAJOR_MINOR}/bin/setup.sh
ENV EFINITY_HOME="/opt/efinity/${EFINITY_MAJOR_MINOR}"

# Install apt package dependencies.
#
# Upgrade:
#
#   ca-certificates
#
# Efinity dependencies (as of 2025.1):
#
#   libgl1
#   libegl1
#   libxkbcommon0
#
# For VS Code "xaver.clang-format" extension:
# 
#   clang-format
#
# Icarus Verilog build dependencies:
#
#   autoconf
#   bison
#   flex
#   g++
#   gcc
#   gperf
#   make
#
# GtkWave:
#
#   gtkwave
#
# RP2040 binaries toolchain, plus native toolchain to build 'pioasm' and 'elf2uf2' tools.
# (See Appendix C: https://datasheets.raspberrypi.com/pico/getting-started-with-pico.pdf)
#
#   build-essential
#   check
#   cmake
#   gcc-arm-none-eabi
#   gdb-multiarch
#   libnewlib-arm-none-eabi
#   libstdc++-arm-none-eabi-newlib
#   ninja-build
#
# OpenOCD build dependencies:
#
#   autoconf
#   automake
#   build-essential
#   libftdi-dev
#   libtool
#   libusb-1.0-0-dev
#   pkg-config
#   texinfo
#
# Verilog-HDL/SystemVerilog/Bluespec SystemVerilog extension dependencies
#
#   universal-ctags
#   verilator
#
# For UART communication with RP2040:
#
#   minicom
#
# Install CC65 toolchain for 6502 development
#
#   cc65
#
# Install VICE emulator for utilities (petcat)
#
#   vice
#
# To fix warnings from Cortex-Debug extension:
# (See https://forums.raspberrypi.com/viewtopic.php?t=333146)
#
#   binutils-multiarch
#
# Tools for website:
#
#   advancecomp
#
# Python support for various tools:
#
#   python3
#   python3-pip
#   python3-venv
#
# PDF and image inspection for AI agents (text extraction, rendering, imaging, and AES support):
#
#   poppler-utils
#   python3-cryptography
#   python3-pil
#   python3-pypdf

# Clipboard support through forwarded Wayland (for gh auth login):
#
#   wl-clipboard

# Use unattended mode for 'apt'
ARG DEBIAN_FRONTEND="noninteractive"

# Install Kitware APT repository so CMake is newer than Ubuntu default.
RUN apt-get update && apt-get -y install --no-install-recommends \
    ca-certificates \
    gpg \
    wget && \
    wget -O - https://apt.kitware.com/keys/kitware-archive-latest.asc 2>/dev/null | \
    gpg --dearmor - | tee /usr/share/keyrings/kitware-archive-keyring.gpg >/dev/null && \
    . /etc/os-release && \
    echo "deb [signed-by=/usr/share/keyrings/kitware-archive-keyring.gpg] https://apt.kitware.com/ubuntu/ ${UBUNTU_CODENAME} main" \
    | tee /etc/apt/sources.list.d/kitware.list >/dev/null && \
    apt-get update && \
    apt-get -y install --no-install-recommends kitware-archive-keyring && \
    apt-get clean && \
    rm -rf /var/lib/apt/lists/*

# From https://apt.kitware.com/
# Pin to 3.x: CMake 4.x removed compat with cmake_minimum_required(VERSION < 3.5)
# which breaks external dependencies (e.g., libyaml). Update when deps are fixed.
ARG CMAKE_VERSION="3.*"
RUN apt-get update && apt-get -y install --no-install-recommends \
    acme \
    advancecomp \
    autoconf \
    automake \
    binutils-multiarch \
    bison \
    build-essential \
    ca-certificates \
    cc65 \
    check \
    clang-format \
    cmake=${CMAKE_VERSION} \
    cmake-data=${CMAKE_VERSION} \
    flex \
    g++ \
    gcc \
    gcc-arm-none-eabi \
    gdb-multiarch \
    gperf \
    gtkwave \
    help2man \
    libegl1 \
    libfl-dev \
    libftdi-dev \
    libgl1 \
    libjim-dev \
    libnewlib-arm-none-eabi \
    libstdc++-arm-none-eabi-newlib \
    libtool \
    libusb-1.0-0-dev \
    libxkbcommon0 \
    make \
    minicom \
    ninja-build \
    pkg-config \
    poppler-utils \
    python3 \
    python3-cryptography \
    python3-pil \
    python3-pip \
    python3-pypdf \
    python3-venv \
    texinfo \
    universal-ctags \
    vice \
    wl-clipboard \
    xz-utils && \
    apt-get clean && \
    rm -rf /var/lib/apt/lists/*

# Fail build if CMake is not installed correctly.
RUN cmake --version

# Use the distro Python for APT-installed PDF and image libraries.
RUN pdftotext -v && \
    /usr/bin/python3 -c "from PIL import Image; from pypdf import PdfReader; from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes"

# Fix warnings from Cortex-Debug extension
# (See https://forums.raspberrypi.com/viewtopic.php?t=333146)
RUN cd /usr/bin && \
    ln -s /usr/bin/objdump objdump-multiarch && \
    ln -s /usr/bin/nm nm-multiarch

# Install Verilator (built from source)
# (Do this early as it takes a while).
# From https://github.com/verilator/verilator/releases
ARG VERILATOR_VERSION="v5.044"
RUN git clone --branch "${VERILATOR_VERSION}" --depth 1 --single-branch \
    https://github.com/verilator/verilator.git /tmp/verilator && \
    cd /tmp/verilator && \
    autoconf && \
    ./configure && \
    make -j$(nproc) && \
    make install && \
    cd /tmp && \
    rm -rf verilator

# Install Icarus Verilog (built from source)
# (Do this early as it takes a while).
# From https://github.com/steveicarus/iverilog/releases
ARG IVERILOG_VERSION="v12_0"
RUN git clone --branch "${IVERILOG_VERSION}" --depth 1 --single-branch \
    https://github.com/steveicarus/iverilog.git /tmp/iverilog && \
    cd /tmp/iverilog && \
    sh autoconf.sh && \
    sh configure && \
    make -j$(nproc) && \
    make install && \
    cd /tmp && \
    rm -rf iverilog

# Install OpenOCD (built from source for RP2040)
# (See: https://datasheets.raspberrypi.com/pico/getting-started-with-pico.pdf)
# '--disable-werror': glibc 2.42+ made strchr() const-preserving, which trips
# OpenOCD's -Werror=discarded-qualifiers in src/jtag/drivers/vdebug.c.
# From https://github.com/raspberrypi/openocd/tags
ARG OPENOCD_VERSION="sdk-2.3.0"
RUN git clone --branch "${OPENOCD_VERSION}" --depth 1 --single-branch \
    https://github.com/raspberrypi/openocd.git /tmp/openocd && \
    cd /tmp/openocd && \
    ./bootstrap && \
    ./configure --disable-werror && \
    make -j$(nproc) && \
    sudo make install && \
    cd /tmp && \
    rm -rf openocd

# Clone Raspberry Pi Pico SDK before building picotool, which uses it.
# (See https://datasheets.raspberrypi.com/pico/getting-started-with-pico.pdf)
# From https://github.com/raspberrypi/pico-sdk/releases
#  and https://github.com/raspberrypi/picotool/releases
ARG PICO_SDK_VERSION="2.3.0"
ENV PICO_SDK_PATH="/opt/pico-sdk"
RUN cd /opt && \
    git clone --branch "${PICO_SDK_VERSION}" --depth 1 --single-branch https://github.com/raspberrypi/pico-sdk.git && \
    cd ${PICO_SDK_PATH} && \
    git submodule update --init --recursive --depth 1 --single-branch

# Install 'picotool': Pico SDK recommends installing this tool separately.
RUN git clone --branch "${PICO_SDK_VERSION}" --depth 1 --single-branch \
    https://github.com/raspberrypi/picotool.git /tmp/picotool && \
    cd /tmp/picotool && \
    mkdir build && \
    cd build && \
    cmake .. && \
    make -j$(nproc) && \
    make install && \
    cd /tmp && \
    rm -rf picotool

# Install Verible (download from chipsalliance)
# From https://github.com/chipsalliance/verible/releases
ARG VERIBLE_VERSION="v0.0-4007-g98bdb38a"
ARG VERIBLE_ARCHIVE="verible-${VERIBLE_VERSION}-linux-static-x86_64.tar.gz"
RUN wget "https://github.com/chipsalliance/verible/releases/download/${VERIBLE_VERSION}/${VERIBLE_ARCHIVE}" -P /tmp && \
    mkdir -p /opt/verible && \
    tar -x -f "/tmp/${VERIBLE_ARCHIVE}" -C /opt/verible --strip-components 1 && \
    rm -f "/tmp/${VERIBLE_ARCHIVE}"
ENV PATH="/opt/verible/bin:${PATH}"

# Install Caddy (static file server to test gh-pages site)
# From https://github.com/caddyserver/caddy/releases
ARG CADDY_VERSION="2.7.6"
RUN curl -fsSL "https://github.com/caddyserver/caddy/releases/download/v${CADDY_VERSION}/caddy_${CADDY_VERSION}_linux_amd64.tar.gz" -o /tmp/caddy.tar.gz && \
    tar -xzf /tmp/caddy.tar.gz -C /tmp && \
    install -m 0755 /tmp/caddy /usr/local/bin/caddy && \
    rm -f /tmp/caddy.tar.gz /tmp/caddy

# Install Typst for generating the user manual.
# From https://github.com/typst/typst/releases
ARG TYPST_VERSION="v0.15.1"
RUN curl -fsSL "https://github.com/typst/typst/releases/download/${TYPST_VERSION}/typst-x86_64-unknown-linux-musl.tar.xz" -o /tmp/typst.tar.xz && \
    tar -xJf /tmp/typst.tar.xz -C /usr/local/bin --strip-components=1 typst-x86_64-unknown-linux-musl/typst && \
    rm -f /tmp/typst.tar.xz && \
    typst --version

# Install Lychee for checking links and anchors in generated documentation.
# From https://github.com/lycheeverse/lychee/releases
ARG LYCHEE_VERSION="lychee-v0.24.2"
RUN curl -fsSL "https://github.com/lycheeverse/lychee/releases/download/${LYCHEE_VERSION}/lychee-x86_64-unknown-linux-musl.tar.gz" -o /tmp/lychee.tar.gz && \
    tar -xzf /tmp/lychee.tar.gz -C /usr/local/bin --strip-components=1 lychee-x86_64-unknown-linux-musl/lychee && \
    rm -f /tmp/lychee.tar.gz && \
    lychee --version

# Install uv (Python package manager for m6502 tests)
# (See: https://github.com/astral-sh/uv)
RUN curl -LsSf https://astral.sh/uv/install.sh | sh
ENV PATH="/root/.local/bin:${PATH}"

# Download required ROMs and disks (with MD5 verification)
# Note: Build context is the .devcontainer folder, so copy relative to it.
ENV ECONOPET_ASSETS_DIR="/opt/econopet"
ENV ECONOPET_MEDIA_DIR="${ECONOPET_ASSETS_DIR}/media"
COPY download.sh /tmp/download.sh
COPY merge-disks.py /tmp/merge-disks.py
COPY patch-os9-keyboard.py /tmp/patch-os9-keyboard.py
RUN chmod +x /tmp/download.sh && \
    /tmp/download.sh "${ECONOPET_ASSETS_DIR}" && \
    rm -f /tmp/download.sh /tmp/merge-disks.py /tmp/patch-os9-keyboard.py
