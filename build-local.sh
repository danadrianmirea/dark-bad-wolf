#!/bin/sh
set -eu
cd "$(dirname "$0")"

# Optional development packages extracted locally with dpkg-deb -x.
deps="$PWD/.build-deps"
if [ -d "$deps/usr/lib" ] && ! pkg-config --exists gtk+-3.0 webkit2gtk-4.1 libsoup-3.0 libxml-2.0 libsecret-1; then
    arch=$(cc -print-multiarch)
    export PKG_CONFIG_PATH="$deps/usr/lib/$arch/pkgconfig:$deps/usr/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    export PKG_CONFIG_SYSROOT_DIR="$deps"
fi

pkg-config --print-errors --exists gtk+-3.0 webkit2gtk-4.1 libsoup-3.0 libxml-2.0 libsecret-1
exec make PREFIX="$HOME/.local" "${@:-badwolf}"
