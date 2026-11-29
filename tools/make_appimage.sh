#!/bin/sh
# make_appimage.sh -- builds dist/EQ-Linux-Parse-x86_64.AppImage.
#
# Runs packaging/appimage-build.sh in an Ubuntu 22.04 container with podman,
# so the AppImage works on older distros too (built on a rolling distro it
# would need that distro's brand new glibc).
#
# tools/make_appimage.sh
# UBUNTU_MIRROR=http://mirror.math.princeton.edu/pub/ubuntu tools/make_appimage.sh
#   (when archive.ubuntu.com can't be reached)
set -eu
cd "$(dirname "$0")/.."
mkdir -p dist
podman run --rm \
	-v "$PWD:/src:ro" \
	-v "$PWD/dist:/dist" \
	-e UBUNTU_MIRROR="${UBUNTU_MIRROR:-}" \
	docker.io/library/ubuntu:22.04 sh /src/packaging/appimage-build.sh
ls -la dist/EQ-Linux-Parse-x86_64.AppImage
