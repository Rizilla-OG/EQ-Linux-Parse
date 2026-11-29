#!/bin/sh
# appimage-build.sh -- runs inside an Ubuntu 22.04 container (see
# tools/make_appimage.sh) and writes EQ-Linux-Parse-x86_64.AppImage to /dist.
#
# Built on Ubuntu 22.04 (glibc 2.35) so the AppImage runs on nearly every
# distro from the last few years. SDL3 isn't packaged there, so it's built
# from source first, with its X11, Wayland, PipeWire, PulseAudio and ALSA
# backends. The source comes in read-only at /src and the AppImage goes to
# /dist (SRC_DIR and DIST_DIR change them; GitHub Actions uses its own).
set -eu

SRC_DIR="${SRC_DIR:-/src}"
DIST_DIR="${DIST_DIR:-/dist}"

SDL_VERSION="${SDL_VERSION:-3.4.20}"
export DEBIAN_FRONTEND=noninteractive

# another Ubuntu mirror, for networks that can't reach archive.ubuntu.com
if [ -n "${UBUNTU_MIRROR:-}" ]; then
	sed -i -e "s|http://archive.ubuntu.com/ubuntu|$UBUNTU_MIRROR|g" \
		-e "s|http://security.ubuntu.com/ubuntu|$UBUNTU_MIRROR|g" /etc/apt/sources.list
fi

apt-get update -q
apt-get install -y -q --no-install-recommends \
	build-essential cmake git pkg-config wget file ca-certificates \
	libpcre2-dev zlib1g-dev libzip-dev libx11-dev libxext-dev \
	libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev libxtst-dev libxkbcommon-dev \
	libgl1-mesa-dev libegl1-mesa-dev libdrm-dev libgbm-dev \
	libasound2-dev libpulse-dev libpipewire-0.3-dev libdbus-1-dev libudev-dev \
	libwayland-dev wayland-protocols libdecor-0-dev

# SDL3
git clone -q --depth 1 --branch "release-$SDL_VERSION" https://github.com/libsdl-org/SDL /tmp/SDL
cmake -S /tmp/SDL -B /tmp/SDL/build -DCMAKE_BUILD_TYPE=Release -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
cmake --build /tmp/SDL/build -j"$(nproc)"
cmake --install /tmp/SDL/build --prefix /usr/local
ldconfig		# so the bundler finds the new libSDL3

# EQ-Linux-Parse, from a copy without the host's build folder
mkdir -p /tmp/eqlp
tar -C "$SRC_DIR" --exclude=./build --exclude=./dist --exclude=./.git -cf - . | tar -C /tmp/eqlp -xf -
cmake -S /tmp/eqlp -B /tmp/eqlp/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build /tmp/eqlp/build -j"$(nproc)"
(cd /tmp/eqlp && ./build/eqlp_tests tests/fixtures)
DESTDIR=/tmp/AppDir cmake --install /tmp/eqlp/build

# bundle the libraries and pack it
cd /tmp
wget -q https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage
chmod +x linuxdeploy-x86_64.AppImage
export LDAI_OUTPUT=EQ-Linux-Parse-x86_64.AppImage
./linuxdeploy-x86_64.AppImage --appimage-extract-and-run --appdir /tmp/AppDir \
	--executable /tmp/AppDir/usr/bin/eq-linux-parse \
	--desktop-file /tmp/AppDir/usr/share/applications/eq-linux-parse.desktop \
	--icon-file /tmp/AppDir/usr/share/icons/hicolor/256x256/apps/eq-linux-parse.png \
	--output appimage
mkdir -p "$DIST_DIR"
cp EQ-Linux-Parse-x86_64.AppImage "$DIST_DIR/"
(cd "$DIST_DIR" && sha256sum EQ-Linux-Parse-x86_64.AppImage > EQ-Linux-Parse-x86_64.AppImage.sha256)
echo "built $DIST_DIR/EQ-Linux-Parse-x86_64.AppImage"
