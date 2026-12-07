# Linux (x86_64) release build on an older glibc, so the binary runs on most distributions
FROM docker.io/library/ubuntu:22.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        gcc make libsdl2-dev ca-certificates \
    && rm -rf /var/lib/apt/lists/*
