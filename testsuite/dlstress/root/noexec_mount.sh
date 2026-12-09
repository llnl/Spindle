#!/bin/bash
# Library and executable on a noexec mount.  Must run as root.
set -eu
SPINDLE=${SPINDLE:?set SPINDLE}; BUILD=${BUILD:?set BUILD}
S="$SPINDLE --launcher=serial --level=high"
M=$(mktemp -d /mnt/dlstress.XXXXXX)
cleanup() { umount "$M" 2>/dev/null || true; rmdir "$M"; }
trap cleanup EXIT
mount -t tmpfs -o noexec,size=64m none "$M"
cp "$BUILD/identity/libcopy1.so" "$M/libnx.so"
cp "$BUILD/t_identity" "$M/t_nx"
cat > /tmp/nx.c <<'C'
#include <stdio.h>
#include <dlfcn.h>
#include <unistd.h>
#include <errno.h>
int main(int c, char **v) { void *h = dlopen(v[1], RTLD_NOW); printf("dlopen: %s\n", h ? "ok" : dlerror());
  execl(v[2], v[2], (char*)0); printf("exec: errno=%d\n", errno); return 0; }
C
gcc -o /tmp/nx /tmp/nx.c -ldl
echo "== native"; /tmp/nx "$M/libnx.so" "$M/t_nx" 2>&1 | head -3
echo "== spindle"; $S /tmp/nx "$M/libnx.so" "$M/t_nx" 2>&1 | grep -v LEAK | head -3
