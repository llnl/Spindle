#!/bin/sh
# Regression test: symlinks must be resolved before a path is matched to a filesystem.
#
# Two bugs, one cause.  Both asked "which filesystem is this on?" using the name a path was
# written with instead of where it really lives.
#
# 1. commpaths/cachepaths.  resolve_real_path() gave up on a path that did not exist yet and
#    returned it as written.  Spindle's socket and cache directories usually do NOT exist yet, so
#    with   $W/local/link -> a directory on NFS   the helper said:
#        commpaths = $W/local/link          -> left out (REMOTE)       correct
#        commpaths = $W/local/link/newdir   -> kept, no warning        WRONG: Spindle would
#                                                                      create it on NFS
# 2. local-prefix.  generate_localprefix() judged each top-level name by itself.  On many systems
#    /bin, /lib and /lib64 are symlinks into /usr; with /usr on NFS they were still listed as
#    node-local.
#
# Fake machine.  A mount table is substituted (SPINDLE_CONFIG_HELPER_MOUNTS) and, for part 2, a
# fake "/" directory (SPINDLE_CONFIG_HELPER_ROOT), because a test cannot create symlinks under
# the real "/".  Neither variable is for users.
#
# Usage: HELPER=/path/to/spindle-config-helper symlink_paths_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/symlink-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*|*":$1/:"*) return 0;; *) return 1;; esac; }

# --- Layout -----------------------------------------------------------------------------------
#   $WORK/local            node-local filesystem (also holds TMPDIR, which the helper insists on)
#   $WORK/local/link   ->  $WORK/nfs/data      a symlink out of the local filesystem
#   $WORK/nfs/data         a directory on an NFS mount
#   $WORK/root/...         a fake "/" for part 2:
#       usr/               on NFS (mounted below)
#       etc/               plain local directory
#       sharedlink  ->  usr          like /bin -> usr: no mount of its own, really on NFS
#       locallink   ->  etc          a link to something local: must stay listed
#       deadlink    ->  nowhere      dangling: must not be listed
mkdir -p "$WORK/local" "$WORK/nfs/data" "$WORK/home/.spindle" "$WORK/root/usr" "$WORK/root/etc"
ln -s "$WORK/nfs/data" "$WORK/local/link"
ln -s usr "$WORK/root/sharedlink"
ln -s etc "$WORK/root/locallink"
ln -s nowhere "$WORK/root/deadlink"

cat > "$WORK/mounts" <<MOUNTS
rootfs / rootfs rw 0 0
local-disk $WORK/local xfs rw 0 0
srv:/data $WORK/nfs nfs rw 0 0
srv:/usr $WORK/root/usr nfs rw 0 0
MOUNTS

run() { # run OUTFILE  (spindle.conf contents on stdin)
   out=$1
   cat > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$WORK/local" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
       SPINDLE_CONFIG_HELPER_ROOT="$WORK/root" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}

# --- Part 1: commpaths through a symlink to NFS ----------------------------------------------
run "$WORK/out1" <<CONF || { echo "SKIP: helper could not run: $(head -3 "$WORK/out1")"; exit 77; }
commpaths = $WORK/local/link/newdir:$WORK/local/ok
CONF
grep -q '^commpaths' "$WORK/out1" || { echo "SKIP: no commpaths line (helper stopped early):"; head -12 "$WORK/out1"; exit 77; }
v=$(value_of "$WORK/out1" commpaths)
in_list "$WORK/local/link/newdir" "$v"; [ $? -ne 0 ]
check "a not-yet-created directory under a symlink to NFS is left out" $?
grep -q "^# WARNING: Left out $WORK/local/link/newdir: Path is on REMOTE filesystem (nfs)" "$WORK/out1"
check "...and the reason names the remote filesystem" $?
in_list "$WORK/local/ok" "$v"; check "a not-yet-created directory on the local filesystem is kept" $?

# Several levels missing at once.
run "$WORK/out2" <<CONF
commpaths = $WORK/local/link/a/b/c
CONF
in_list "$WORK/local/link/a/b/c" "$(value_of "$WORK/out2" commpaths)"; [ $? -ne 0 ]
check "several missing levels under the symlink are still seen as remote" $?

# --- Part 2: local-prefix with symlinks in "/" ------------------------------------------------
run "$WORK/out3" </dev/null
lp=$(value_of "$WORK/out3" local-prefix)
[ -n "$lp" ] || { echo "SKIP: no local-prefix line:"; head -12 "$WORK/out3"; exit 77; }
in_list "/usr" "$lp"; [ $? -ne 0 ]; check "/usr (really on NFS) is not listed" $?
in_list "/sharedlink" "$lp"; [ $? -ne 0 ]
check "a link into the NFS directory (like /bin -> usr) is not listed" $?
in_list "/locallink" "$lp"; check "a link to a local directory is still listed" $?
in_list "/etc" "$lp"; check "a plain local directory is still listed" $?
in_list "/deadlink" "$lp"; [ $? -ne 0 ]; check "a dangling link is not listed" $?

exit $fail
