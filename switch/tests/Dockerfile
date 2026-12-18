# Linux headless test environment for the Switch renderer.
#
# The container is separate from xmb-dev on purpose: xmb-dev holds the
# devkitA64 toolchain and must not grow a desktop GL/X11 stack.  This image
# builds the same C++23 module sources with the host GCC, Mesa llvmpipe and
# SDL2, and renders deterministic scenes under Xvfb.
FROM debian:trixie-slim

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    pkg-config \
    git \
    ca-certificates \
    libsdl2-dev \
    libsdl2-image-dev \
    libfreetype-dev \
    libharfbuzz-dev \
    libgles2-mesa-dev \
    libegl1-mesa-dev \
    libgl1-mesa-dev \
    libavformat-dev \
    libavcodec-dev \
    libavutil-dev \
    libcurl4-openssl-dev \
    libjansson-dev \
    ffmpeg \
    xvfb \
    xauth \
    imagemagick \
    mesa-utils \
    glslang-tools \
    python3 \
    fonts-noto-cjk \
    libvulkan1 \
    mesa-vulkan-drivers \
    vulkan-tools \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
