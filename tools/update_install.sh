#!/bin/sh
# update_install.sh -- builds the Arch package from this source tree (tests
# included) and installs it over the one in /usr.
#
# tools/update_install.sh          build, then ask for your password to install
# tools/update_install.sh --build  only build; prints the install line
set -eu
cd "$(dirname "$0")/../packaging/arch"
rm -f eq-linux-parse-*.pkg.tar.zst
# makepkg writes the version it works out into the PKGBUILD: keep it exactly as it was
cp PKGBUILD PKGBUILD.keep
trap 'mv -f PKGBUILD.keep PKGBUILD' EXIT
makepkg -f --noconfirm
package=$(ls -t eq-linux-parse-*.pkg.tar.zst | head -1)
if [ "${1:-}" = "--build" ]; then
	echo "built $PWD/$package"
	echo "install it with: sudo pacman -U $PWD/$package"
else
	sudo pacman -U --noconfirm "$package"
fi
