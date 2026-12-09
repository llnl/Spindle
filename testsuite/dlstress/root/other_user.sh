#!/bin/bash
# Libraries unreadable because of ownership.  Must run as root; runs test as $SUDO_USER.
set -eu
SPINDLE=${SPINDLE:?set SPINDLE}; BUILD=${BUILD:?set BUILD}
S="$SPINDLE --launcher=serial --level=high"
U=${SUDO_USER:?run via sudo so SUDO_USER is set}
D=$(mktemp -d /opt/dlstress-own.XXXXXX); chmod 755 "$D"
trap 'rm -rf "$D"' EXIT
cp "$BUILD/identity/libcopy1.so" "$D/lib0640.so"; chown root:root "$D/lib0640.so"; chmod 0640 "$D/lib0640.so"
mkdir "$D/dir0711"; cp "$BUILD/identity/libcopy1.so" "$D/dir0711/libok.so"; chown -R root:root "$D/dir0711"; chmod 0711 "$D/dir0711"
mkdir "$D/dir0700"; cp "$BUILD/identity/libcopy1.so" "$D/dir0700/libok.so"; chown -R root:root "$D/dir0700"; chmod 0700 "$D/dir0700"
cat > /tmp/ou.c <<'C'
#include <stdio.h>
#include <dlfcn.h>
int main(int c, char **v) { for (int i = 1; i < c; i++) { void *h = dlopen(v[i], RTLD_NOW); printf("%s: %s\n", v[i], h ? "ok" : dlerror()); } return 0; }
C
gcc -o "$D/ou" /tmp/ou.c -ldl; chmod 755 "$D/ou"
echo "== native"; su "$U" -c "$D/ou $D/lib0640.so $D/dir0711/libok.so $D/dir0700/libok.so"
echo "== spindle"; su "$U" -c "$S $D/ou $D/lib0640.so $D/dir0711/libok.so $D/dir0700/libok.so" | grep -v LEAK
