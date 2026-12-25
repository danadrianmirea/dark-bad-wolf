#!/bin/sh
set -eu
cd "$(dirname "$0")"
deps="gtk+-3.0 webkit2gtk-4.1 libsoup-3.0 libxml-2.0"
if pkg-config --exists libsecret-1; then
    exec make PREFIX="$HOME/.local" badwolf
fi
export CPATH="../dev/usr/include/libsecret-1${CPATH:+:$CPATH}"
exec make PREFIX="$HOME/.local" DEPS="$deps" LIBS="$(pkg-config --libs "$deps") -l:libsecret-1.so.0" badwolf
