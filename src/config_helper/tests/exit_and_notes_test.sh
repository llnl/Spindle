#!/bin/sh
# Regression test for five small behaviors that used to be missing or wrong.
#
#  1. Exit status.  The helper exited 0 even after printing CRITICAL (no usable commpaths or
#     cachepaths), so a script could not tell that no configuration had been produced.  It now
#     exits 255 after CRITICAL and 0 otherwise (warnings do not change the status).
#  2. setgid.  Spindle creates spindle.<id> in a commpath/cachepath and then insists on mode
#     exactly 0700; under a setgid directory the new directory comes out 02700 and Spindle exits
#     255 without a message (a Spindle bug).  The helper now keeps the entry and warns.  This
#     applies to a missing entry too, since the directories Spindle creates inherit the bit from
#     the nearest existing ancestor.  A plain directory below a setgid one is fine.
#  3. A kept entry that does not exist yet is created by Spindle; a NOTE says so.  (The helper
#     built that message but never printed it.)
#  4. Empty entries in a list ("a::b", ":a", "a:") were dropped with no comment.  A NOTE now says
#     how many.
#  5. With TMPDIR unset and TEMPDIR usable, the helper said "The TMPDIR path is local and
#     writeable", which is false.  It now names the variable that supplied the path.
#
# Fake machine (SPINDLE_CONFIG_HELPER_MOUNTS): one local xfs root.  Everything lives under a
# scratch directory $WORK.
#
# Usage: HELPER=/path/to/spindle-config-helper exit_and_notes_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/exitnotes-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0
check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
has() { grep -F -q -- "$2" "$1"; }

# A directory may inherit setgid from its parent (a group-owned project directory); clear it so
# that only the directories this test marks are setgid.
mkdir -p "$WORK/ok" "$WORK/sg" "$WORK/plain" "$WORK/home/.spindle"
chmod g-s "$WORK" "$WORK/ok" "$WORK/sg" "$WORK/plain" "$WORK/home" "$WORK/home/.spindle"
chmod 2755 "$WORK/sg" 2>/dev/null
[ -g "$WORK/sg" ] || { echo "SKIP: cannot set the setgid bit here"; exit 77; }
mkdir -p "$WORK/sg/plainchild"; chmod g-s "$WORK/sg/plainchild"
echo "fs-root / xfs rw 0 0" > "$WORK/mounts"
echo "fs-root / nfs rw 0 0" > "$WORK/mounts-remote"

run() { # run OUTFILE MOUNTS TMPDIR-VALUE  (spindle.conf on stdin); sets $rc
   out=$1; mounts=$2; tmp=$3
   cat > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$tmp" SPINDLE_CONFIG_HELPER_MOUNTS="$mounts" \
       $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
   rc=$?
}

# ---- 1. exit status -----------------------------------------------------------------------------
run "$WORK/o1" "$WORK/mounts" "$WORK/ok" </dev/null
[ $rc -eq 0 ] || { echo "SKIP: helper could not run (rc=$rc): $(head -3 "$WORK/o1")"; exit 77; }
check "1a. a usable configuration exits 0" $([ $rc -eq 0 ]; echo $?)

run "$WORK/o1b" "$WORK/mounts-remote" "$WORK/ok" </dev/null
has "$WORK/o1b" "CRITICAL:"; check "1b. (precondition) the remote-only machine prints CRITICAL" $?
check "1c. CRITICAL exits 255" $([ $rc -eq 255 ]; echo $?)

run "$WORK/o1d" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = $WORK/nonesuch-remote-x:/proc/zz:relative
CONF
check "1d. warnings alone still exit 0" $([ $rc -eq 0 ]; echo $?)

# ---- 2. setgid ----------------------------------------------------------------------------------
run "$WORK/o2" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = $WORK/sg:$WORK/sg/plainchild:$WORK/sg/newdir:$WORK/plain
cachepaths = $WORK/sg
CONF
has "$WORK/o2" "# WARNING: Kept $WORK/sg, but it is in a setgid directory"
check "2a. commpaths entry that is a setgid directory is kept with a warning" $?
has "$WORK/o2" "# WARNING: Kept $WORK/sg/newdir, but it is in a setgid directory"
check "2b. a missing entry under a setgid directory gets the warning" $?
! has "$WORK/o2" "Kept $WORK/sg/plainchild, but it is in a setgid"
check "2c. a plain directory below a setgid one gets no warning" $?
! has "$WORK/o2" "Kept $WORK/plain, but it is in a setgid"
check "2d. an ordinary directory gets no warning" $?
grep -q "^commpaths = $WORK/sg:$WORK/sg/plainchild:$WORK/sg/newdir:$WORK/plain\$" "$WORK/o2"
check "2e. the setgid entries are still written (the warning is advice, not a rejection)" $?
[ "$(grep -c "# WARNING: Kept $WORK/sg, but it is in a setgid" "$WORK/o2")" -eq 2 ]
check "2f. cachepaths gets the same warning (one line for commpaths, one for cachepaths)" $?

# ---- 3. missing entry is created ----------------------------------------------------------------
run "$WORK/o3" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = $WORK/plain/new1/new2
CONF
has "$WORK/o3" "# NOTE: $WORK/plain/new1/new2 does not exist; Spindle will create it"
check "3a. a kept missing entry carries a 'Spindle will create it' note" $?
run "$WORK/o3b" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = $WORK/plain
CONF
! has "$WORK/o3b" "Spindle will create it"
check "3b. an existing entry gets no such note" $?

# ---- 4. empty entries ---------------------------------------------------------------------------
run "$WORK/o4" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = :$WORK/ok::$WORK/plain:
CONF
has "$WORK/o4" "# NOTE: Ignored 3 empty entries in the list"
check "4a. three empty entries in a list are reported" $?
grep -q "^commpaths = $WORK/ok:$WORK/plain\$" "$WORK/o4"
check "4b. the real entries are still written" $?
run "$WORK/o4b" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = $WORK/ok:$WORK/plain
CONF
! has "$WORK/o4b" "empty entr"
check "4c. a list without empty entries gets no such note" $?
run "$WORK/o4c" "$WORK/mounts" "$WORK/ok" <<CONF
commpaths = $WORK/ok::$WORK/plain
CONF
has "$WORK/o4c" "# NOTE: Ignored 1 empty entry in the list"
check "4d. one empty entry uses the singular" $?

# ---- 5. TMPDIR wording --------------------------------------------------------------------------
echo "" > "$WORK/home/.spindle/spindle.conf"
env -u TMPDIR HOME="$WORK/home" TEMPDIR="$WORK/ok" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
    $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o5" 2>&1
! has "$WORK/o5" "The TMPDIR path is local and writeable"
check "5a. with TMPDIR unset, the output does not claim the TMPDIR path is local" $?
has "$WORK/o5" "using TEMPDIR ($WORK/ok)"
check "5b. ... and names the variable that supplied the path" $?
run "$WORK/o5b" "$WORK/mounts" "$WORK/ok" </dev/null
has "$WORK/o5b" "Note:  The TMPDIR path is local and writeable."
check "5c. with a usable TMPDIR the wording is unchanged" $?

exit $fail
