# Build and test environment for the Linux version.
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    g++ cmake ninja-build qt6-base-dev qt6-pdf-dev qt6-image-formats-plugins qt6-svg-plugins qt6-qpa-plugins libcups2-dev \
    fonts-liberation fonts-dejavu-core xvfb xauth poppler-utils qpdf file dpkg-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
