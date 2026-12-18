#!/bin/sh
# Regression test: reading the mount table (/proc/mounts) the way the kernel means it.
#
# Two bugs, both found by re-reading parse_mounts() in Dec 2026:
#
# 1. Octal escapes.  /proc/mounts separates fields with spaces, so a space inside a mount point is
#    written as \040 (tab \011, newline \012, backslash \134).  The helper compared the escaped
#    text with real paths, so a mount at "/mnt/my data" matched nothing: a directory on an NFS
#    mount with a space in its name was reported as living on whatever contained it.
#
# 2. Stacked mounts.  When two mounts have the same mount point the LAST one listed is the one in
#    effect (it was mounted on top).  The helper kept the first, so NFS mounted over a local
#    directory still looked local.
#
# Both are exercised through TMPDIR, because the helper rejects a TMPDIR that is on a remote
# filesystem ("not a local, writeable filesystem") and falls back to /tmp; which of the two
# happens tells us how the mount table was read.  (A commpaths entry cannot be used for the
# space case: Spindle itself fails on a commpath containing a space, so the helper would add an
# unrelated warning; see "KNOWN SPINDLE BUGS" in the man page.)
#
# Layout of the fake machine, built under a scratch directory $WORK:
#     $WORK/local              a local filesystem (xfs); also where TMPDIR points
#     $WORK/local/with space   a directory whose name needs the \040 escape
#     $WORK/local/stacked      a directory that is a mount point in checks 2 and 3
# The control run must succeed first; if it does not, the environment is unusable and the test
# SKIPs rather than reporting a misleading failure.
#
# A mount table is substituted (SPINDLE_CONFIG_HELPER_MOUNTS) so the test does not depend on what
# the machine running it has mounted.
#
# Usage: HELPER=/path/to/spindle-config-helper mount_table_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/mounttable-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }

mkdir -p "$WORK/local/with space" "$WORK/local/stacked" "$WORK/home/.spindle"
: > "$WORK/home/.spindle/spindle.conf"

# $1 = mount table file, $2 = TMPDIR; prints the helper's output file name
run() {
   env HOME="$WORK/home" TMPDIR="$2" SPINDLE_CONFIG_HELPER_MOUNTS="$1" \
       $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out" 2>&1
}
tmpdir_is_local() { grep -q 'Note:  The TMPDIR path is local and writeable' "$WORK/out"; }
tmpdir_rejected() { grep -q 'TMPDIR environment variable is not a local, writeable filesystem' "$WORK/out"; }

# Control: with no remote mount at all the helper accepts this TMPDIR.  If it does not, the
# environment is unsuitable and the checks below would prove nothing.
printf 'rootfs / ext4 rw 0 0\nlocal-disk %s/local xfs rw 0 0\n' "$WORK" > "$WORK/m0"
run "$WORK/m0" "$WORK/local/with space" || { echo "SKIP: helper could not run: $(head -3 "$WORK/out")"; exit 77; }
tmpdir_is_local || { echo "SKIP: control run did not accept TMPDIR:"; head -12 "$WORK/out"; exit 77; }
check "control: TMPDIR containing a space is accepted when nothing remote is mounted" 0

# 1. NFS mounted at ".../with space", written the way /proc/mounts writes it.
printf 'rootfs / ext4 rw 0 0\nlocal-disk %s/local xfs rw 0 0\nsrv:/x %s/local/with\\040space nfs rw 0 0\n' "$WORK" "$WORK" > "$WORK/m1"
run "$WORK/m1" "$WORK/local/with space"
tmpdir_rejected; check 'a mount point written with \040 is recognized (TMPDIR on it is rejected as remote)' $?

# 2. Same mount point listed twice: local first, NFS last.  The NFS one is in effect.
printf 'rootfs / ext4 rw 0 0\nlocal-disk %s/local xfs rw 0 0\nold-disk %s/local/stacked xfs rw 0 0\nsrv:/x %s/local/stacked nfs rw 0 0\n' "$WORK" "$WORK" "$WORK" > "$WORK/m2"
run "$WORK/m2" "$WORK/local/stacked"
tmpdir_rejected; check "of two mounts at one mount point, the later one (NFS) is used" $?

# ... and the other way round: NFS first, local mounted over it, so local is in effect.
printf 'rootfs / ext4 rw 0 0\nlocal-disk %s/local xfs rw 0 0\nsrv:/x %s/local/stacked nfs rw 0 0\nnew-disk %s/local/stacked xfs rw 0 0\n' "$WORK" "$WORK" "$WORK" > "$WORK/m3"
run "$WORK/m3" "$WORK/local/stacked"
tmpdir_is_local; check "...and when the local one is listed last it is the one used" $?

exit $fail
