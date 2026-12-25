#!/bin/sh
LD_LIBRARY_PATH="/home/adi/.local/opt/libgcrypt-1.10.4/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LD_LIBRARY_PATH
exec ./badwolf "$@"
