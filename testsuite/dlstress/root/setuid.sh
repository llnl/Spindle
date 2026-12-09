#!/bin/bash
# setuid binary inside a spindle session (AT_SECURE drops LD_AUDIT).  Must run as root.
set -eu
SPINDLE=${SPINDLE:?set SPINDLE}; BUILD=${BUILD:?set BUILD}
S="$SPINDLE --launcher=serial --level=high"
D=$(mktemp -d /opt/dlstress-suid.XXXXXX)
trap 'rm -rf "$D"' EXIT
cp "$BUILD/t_fdopen_child" "$D/child"
cat > /tmp/su.c <<'C'
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/auxv.h>
#include <sys/wait.h>
int main(int c, char **v) { printf("AT_SECURE=%ld LD_AUDIT=%s\n", getauxval(AT_SECURE), getenv("LD_AUDIT") ? "set" : "unset");
  setuid(getuid()); pid_t p = fork(); if (!p) { execl(v[1], v[1], "0", (char*)0); _exit(127); }
  int st; waitpid(p, &st, 0); printf("child exit %d\n", WEXITSTATUS(st)); return 0; }
C
gcc -o "$D/suid" /tmp/su.c; chown root "$D/suid"; chmod 4755 "$D/suid"
SUDO_USER=${SUDO_USER:-nobody}
echo "== native (as $SUDO_USER)"; su "$SUDO_USER" -c "$D/suid $D/child"
echo "== spindle (as $SUDO_USER)"; su "$SUDO_USER" -c "$S $D/suid $D/child" | grep -v LEAK
