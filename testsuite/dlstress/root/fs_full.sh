#!/bin/bash
# Spindle cache on a nearly-full tmpfs.  Must run as root.
set -eu
SPINDLE=${SPINDLE:?set SPINDLE}; BUILD=${BUILD:?set BUILD}
M=$(mktemp -d /mnt/dlstress-full.XXXXXX)
cleanup() { umount "$M" 2>/dev/null || true; rmdir "$M"; }
trap cleanup EXIT
mount -t tmpfs -o size=1m none "$M"; chmod 1777 "$M"
echo "== spindle with TMPDIR=$M (1 MiB); loading a 256 MiB-bss lib and a 64 MiB sparse lib"
TMPDIR=$M $SPINDLE --launcher=serial --level=high "$BUILD/t_oddelf" 2>&1 | grep -v LEAK | grep -E "^==|dlopen|exit" | head -30
