# Windows (x86_64) cross build: MinGW-w64 + SDL2 development files
FROM docker.io/library/ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        gcc-mingw-w64-x86-64 binutils-mingw-w64-x86-64 make curl ca-certificates zip \
    && rm -rf /var/lib/apt/lists/*
ARG SDL2=2.32.10
RUN curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-${SDL2}/SDL2-devel-${SDL2}-mingw.tar.gz \
        | tar xz -C /opt && mv /opt/SDL2-${SDL2}/x86_64-w64-mingw32 /opt/sdl2
