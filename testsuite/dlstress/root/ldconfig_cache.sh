#!/bin/bash
# Library found only through ld.so.cache (LA_SER_CONFIG).  Must run as root.
set -eu
SPINDLE=${SPINDLE:?set SPINDLE}; BUILD=${BUILD:?set BUILD}
S="$SPINDLE --launcher=serial --level=high"
D=$(mktemp -d /opt/dlstress.XXXXXX)
cleanup() { rm -f /etc/ld.so.conf.d/zz-dlstress.conf; ldconfig; rm -rf "$D"; }
trap cleanup EXIT
gcc -shared -fPIC -o "$D/libviacache.so" -DLIBID='"viacache"' "$BUILD/../src/libid.c" -Wl,-soname,libviacache.so
echo "$D" > /etc/ld.so.conf.d/zz-dlstress.conf; ldconfig
ldconfig -p | grep viacache
cat > /tmp/vc.c <<'C'
#include <stdio.h>
#include <dlfcn.h>
#include <link.h>
int main(void) { void *h = dlopen("libviacache.so", RTLD_NOW); struct link_map *m;
  if (!h) { printf("fail: %s\n", dlerror()); return 1; } dlinfo(h, RTLD_DI_LINKMAP, &m); printf("l_name=%s\n", m->l_name); return 0; }
C
gcc -o /tmp/vc /tmp/vc.c -ldl
echo "== native"; /tmp/vc; echo "== spindle"; $S /tmp/vc
