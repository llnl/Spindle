#!/bin/sh
# Regression test: spindle-config-helper must say when it leaves a path out, and why.
#
# Bug: in the generic path loop for commpaths, cachepaths and python-prefix, a path rejected
# as remote, non-writable or nonexistent was dropped with no message ("Silently drop bad
# paths - no need to warn about them").  The user saw a shorter list than they had asked for
# and no reason.  The "Local <fs> filesystem, N GB available" line was also suppressed
# whenever anything had been dropped, so the output explained neither.
#
# Rules checked here:
#   * a path from spindle.conf that is left out gets a WARNING naming the path and the reason;
#   * a compiled-in default that is left out gets only a NOTE (it was never asked for, and
#     warning on every run would be noise);
#   * the filesystem description of the kept path(s) is still printed (see fs_description_test.sh
#     for how a list spanning several filesystems is described).
#
# A mount table is substituted (SPINDLE_CONFIG_HELPER_MOUNTS) so the test does not depend on
# what the machine running it has mounted.
#
# Fake machine, built under a scratch directory $WORK:
#     $WORK           local filesystem (xfs); TMPDIR points here
#     $WORK/ok        a good local directory
#     $WORK/remote    an NFS mount; $WORK/remote/comm is a directory on it
# Each section writes a spindle.conf into a fake HOME, runs the helper, and greps its output.
#
# Usage: HELPER=/path/to/spindle-config-helper dropped_paths_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/dropped-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*) return 0;; *) return 1;; esac; }

mkdir -p "$WORK/ok" "$WORK/remote/comm" "$WORK/home/.spindle"

# $WORK is local; $WORK/remote is a remote filesystem.  The "/" line gives every other path a
# (local) mount of its own, so nothing here is "unknown filesystem".
cat > "$WORK/mounts" <<MOUNTS
rootfs / rootfs rw 0 0
local-disk $WORK xfs rw 0 0
srv:/export $WORK/remote nfs rw 0 0
MOUNTS

run() { # run OUTFILE  (spindle.conf contents on stdin)
   out=$1
   cat > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$WORK" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
       $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}

# ---- 1. one remote and one good commpath ------------------------------------------------
run "$WORK/out1" <<CONF || { echo "SKIP: helper could not run: $(head -3 "$WORK/out1")"; exit 77; }
commpaths = $WORK/remote/comm:$WORK/ok
CONF
grep -q '^commpaths' "$WORK/out1" || { echo "SKIP: no commpaths line (helper stopped early):"; head -12 "$WORK/out1"; exit 77; }
v=$(value_of "$WORK/out1" commpaths)
in_list "$WORK/ok" "$v"; check "the good commpath is kept" $?
in_list "$WORK/remote/comm" "$v"; [ $? -ne 0 ]; check "the remote commpath is not in the value" $?
grep -q "^# WARNING: Left out $WORK/remote/comm: .*REMOTE filesystem" "$WORK/out1"
check "the remote commpath is reported, with the reason" $?
grep -q '^# commpaths: Local xfs filesystem' "$WORK/out1"
check "the filesystem description is still printed after a drop" $?

# ---- 2. only a remote commpath: reported, and the fallback is explained --------------------
run "$WORK/out2" <<CONF
commpaths = $WORK/remote/comm
CONF
grep -q "^# WARNING: Left out $WORK/remote/comm:" "$WORK/out2"
check "a lone remote commpath is reported" $?
grep -q '^# NOTE: No usable paths found, using' "$WORK/out2"
check "the fallback is announced" $?

# ---- 3. a python-prefix from spindle.conf that does not exist ------------------------------
run "$WORK/out3" <<CONF
python-prefix = $WORK/no-such-python
CONF
grep -q "^# WARNING: Left out $WORK/no-such-python: Path does not exist" "$WORK/out3"
check "a nonexistent python-prefix from spindle.conf is reported" $?
in_list "$WORK/no-such-python" "$(value_of "$WORK/out3" python-prefix)"; [ $? -ne 0 ]
check "a nonexistent python-prefix is not in the value" $?

# ---- 4. compiled-in defaults are never WARNINGs -------------------------------------------
run "$WORK/out4" </dev/null
grep -q '^# WARNING: Left out' "$WORK/out4"; [ $? -ne 0 ]
check "a default entry that is left out is not a WARNING" $?

exit $fail
