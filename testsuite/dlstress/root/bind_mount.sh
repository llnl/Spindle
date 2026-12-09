#!/bin/bash
# Same library visible under two paths via bind mount.  Must run as root.
set -eu
SPINDLE=${SPINDLE:?set SPINDLE}; BUILD=${BUILD:?set BUILD}
S="$SPINDLE --launcher=serial --level=high"
M=$(mktemp -d /mnt/libc-alias.XXXXXX)   # path deliberately contains "libc-"
cleanup() { umount "$M" 2>/dev/null || true; rmdir "$M"; }
trap cleanup EXIT
mount --bind "$BUILD/identity" "$M"
cat > /tmp/bm.c <<'C'
#include <stdio.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
int main(int c, char **v) { void *a = dlopen(v[1], RTLD_NOW), *b = dlopen(v[2], RTLD_NOW);
  printf("a=%s b=%s same=%s\n", a?"ok":dlerror(), b?"ok":dlerror(), a==b?"yes":"no");
  int fd = open("/dev/null", O_RDONLY); close(fd); printf("close ok\n"); return 0; }
C
gcc -o /tmp/bm /tmp/bm.c -ldl
echo "== native"; /tmp/bm "$BUILD/identity/libcopy1.so" "$M/libcopy1.so"
echo "== spindle"; $S /tmp/bm "$BUILD/identity/libcopy1.so" "$M/libcopy1.so"
