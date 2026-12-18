#!/bin/sh
# Regression test: the comment above commpaths/cachepaths must describe EVERY filesystem the kept
# paths are on, not just the first one.
#
# Bug: the helper printed one line, "# commpaths: Local xfs filesystem, 900GB available", built
# from the first kept entry only.  With  commpaths = /dev/shm/x:/tmp:/scratch/me  the entries are
# on three different filesystems, yet the line read as if it covered the whole setting.
#
# Behavior checked here:
#   * every kept entry on ONE filesystem  -> one line, wording unchanged from before:
#         # commpaths: Local xfs filesystem, 900GB available
#   * entries on SEVERAL filesystems      -> one line per filesystem naming its entries, in order of
#     first appearance, entries on the same filesystem sharing a line even if not adjacent:
#         # commpaths: /a/x, /a/z: Local xfs filesystem, 900GB available
#         # commpaths: /b/y: Local tmpfs filesystem, 251GB available
#   * an entry on an UNKNOWN filesystem is left out (WARNING: Left out ...), so it has no line;
#   * a kernel filesystem (/proc) is described as such.
#
# Fake machine (SPINDLE_CONFIG_HELPER_MOUNTS), under a scratch directory $WORK:
#     $WORK/a   xfs      $WORK/b   tmpfs      $WORK/c   ext4      $WORK/unmounted   under no mount
# TMPDIR is $WORK/a.  The "GB available" figure comes from the real filesystem under $WORK (the
# helper calls statvfs() on the real path), so the checks match it with a pattern, not a number.
#
# Usage: HELPER=/path/to/spindle-config-helper fs_description_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/fsdesc-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
# described FILE NAME PATHS FSTYPE: is there a line "# NAME: PATHS: Local FSTYPE filesystem, ..."?
described() { grep -F -q "# $2: $3: Local $4 filesystem," "$1"; }
count() { grep -c "^# $2: " "$1"; }

mkdir -p "$WORK/a/x" "$WORK/a/z" "$WORK/b/y" "$WORK/c/w" "$WORK/unmounted" "$WORK/home/.spindle"
cat > "$WORK/mounts" <<MOUNTS
fs-a $WORK/a xfs rw 0 0
fs-b $WORK/b tmpfs rw 0 0
fs-c $WORK/c ext4 rw 0 0
MOUNTS

run() { # run OUTFILE  (spindle.conf contents on stdin)
   out=$1
   cat > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$WORK/a" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
       $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}

# ---- 1. several entries, one filesystem: a single line, wording unchanged ----------------------
run "$WORK/o1" <<CONF || { echo "SKIP: helper could not run: $(head -3 "$WORK/o1")"; exit 77; }
commpaths = $WORK/a/x:$WORK/a/z
CONF
grep -q '^commpaths' "$WORK/o1" || { echo "SKIP: no commpaths line (helper stopped early):"; head -12 "$WORK/o1"; exit 77; }
[ "$(count "$WORK/o1" commpaths)" -eq 1 ]; check "entries on one filesystem get exactly one description line" $?
grep -q '^# commpaths: Local xfs filesystem, [0-9]*GB available$' "$WORK/o1"
check "...in the original wording, without a path list" $?

# ---- 2. one entry on each of three filesystems -------------------------------------------------
run "$WORK/o2" <<CONF
commpaths = $WORK/a/x:$WORK/b/y:$WORK/c/w
CONF
[ "$(count "$WORK/o2" commpaths)" -eq 3 ]; check "three filesystems give three description lines" $?
described "$WORK/o2" commpaths "$WORK/a/x" xfs;   check "the xfs entry is described, by name" $?
described "$WORK/o2" commpaths "$WORK/b/y" tmpfs; check "the tmpfs entry is described, by name" $?
described "$WORK/o2" commpaths "$WORK/c/w" ext4;  check "the ext4 entry is described, by name" $?

# ---- 3. interleaved: entries on one filesystem share a line wherever they appear ------------------
run "$WORK/o3" <<CONF
cachepaths = $WORK/a/x:$WORK/b/y:$WORK/a/z
CONF
[ "$(count "$WORK/o3" cachepaths)" -eq 2 ]; check "interleaved entries on two filesystems give two lines" $?
described "$WORK/o3" cachepaths "$WORK/a/x, $WORK/a/z" xfs; check "non-adjacent entries on one filesystem share a line, in order" $?
# order of lines follows first appearance: the xfs line comes before the tmpfs line
l_xfs=$(grep -n -F "Local xfs filesystem" "$WORK/o3" | head -1 | cut -d: -f1)
l_tmp=$(grep -n -F "Local tmpfs filesystem" "$WORK/o3" | head -1 | cut -d: -f1)
[ -n "$l_xfs" ] && [ -n "$l_tmp" ] && [ "$l_xfs" -lt "$l_tmp" ]; check "lines are in order of first appearance" $?

# ---- 4. an unknown filesystem is left out, so has no line of its own --------------------------------------------
run "$WORK/o4" <<CONF
commpaths = $WORK/unmounted:$WORK/c/w
CONF
grep -q '^# commpaths: Local ext4 filesystem, [0-9]*GB available$' "$WORK/o4"
check "the known entry is described (single-filesystem wording) when the other entry is left out" $?
grep -F -q "# commpaths: $WORK/unmounted: " "$WORK/o4"; [ $? -ne 0 ]
check "the unknown entry gets no description line" $?
grep -F -q "WARNING: Left out $WORK/unmounted: Cannot determine filesystem type" "$WORK/o4"
check "...because it is left out, with its own warning" $?

run "$WORK/o4b" <<CONF
commpaths = $WORK/unmounted
CONF
grep -F -q "# commpaths: $WORK/unmounted" "$WORK/o4b"; [ $? -ne 0 ]
check "a lone unknown entry gets no description line of its own (the setting falls back to TMPDIR)" $?

# ---- 5. a kernel filesystem is described as one ------------------------------------------------
run "$WORK/o5" <<CONF
commpaths = /proc/self:$WORK/a/x
CONF
grep -F -q "# commpaths: /proc/self: Kernel filesystem" "$WORK/o5"; check "a /proc entry is described as a kernel filesystem" $?
described "$WORK/o5" commpaths "$WORK/a/x" xfs; check "...and the local entry beside it is still described" $?

exit $fail
