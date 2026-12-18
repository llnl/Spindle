#!/bin/sh
# Regression test for how spindle-config-helper builds its python-prefix line.
#
# Bug (a NERSC system, Dec 2026): discovery found two python locations, /usr (sys.prefix) and
# /opt/nersc/pymon (a sys.path entry that holds modules and has no bin/).  The output said
# "NOTE: Added /opt/nersc/pymon from Python discovery" but python-prefix listed only /usr,
# because every entry was required to contain bin/python* and the failing one was dropped
# silently.  Module directories must be kept, and the notes must agree with the result.
#
# Unlike the other tests this one does not fake the machine: it runs the real python3 found on
# PATH, with PYTHONPATH / PYTHONHOME set to scratch directories, and reads the helper's
# python-prefix output.  Discovery is therefore real, and the checks only assert about the scratch
# directories this test created, never about what the system python happens to contain.
# Sections: 1-2 module directories; 3 nonexistent entry; 4 bogus PYTHONHOME; 5-6 files on sys.path;
# 7 a PYTHONHOME whose path contains a space; 8 the user/group-name heuristic; 9 the filesystem rule.
#
# Usage: HELPER=/path/to/spindle-config-helper python_prefix_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1") if the MPI build
#                           cannot be started as a singleton.
# Exit status: 0 pass, 77 skipped (no python3, or the helper cannot run), anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3 on PATH"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/pyprefix-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/home/.spindle" "$WORK/tmpd"
WORK=$(cd "$WORK" && pwd -P)
fail=0

# A python that is not on a remote filesystem is not suggested (Local: no need to cache; Unproven:
# not shown to be remote), so what the checks below see would depend on the machine running the
# test.  Fix it: the scratch tree is NFS, except $WORK/tmpd, which is local and holds TMPDIR (the
# helper insists on a local TMPDIR).  Section 9 adds local and unproven directories.
cat > "$WORK/mounts" <<MOUNTS
srv:/export $WORK nfs rw 0 0
local-disk $WORK/tmpd xfs rw 0 0
MOUNTS
SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts"; export SPINDLE_CONFIG_HELPER_MOUNTS
TMPDIR="$WORK/tmpd"; export TMPDIR

# The helper does not suggest a discovered python whose path contains the current user's or group's
# name (section 8).  This scratch tree lives under TMPDIR, which usually is under the user's home,
# so fix the names the helper sees to something that cannot match (sections 1-7), and to chosen
# names in section 8.  The real names would make results depend on who runs the test.
SPINDLE_CONFIG_HELPER_NAMES=nobody-matches-this; export SPINDLE_CONFIG_HELPER_NAMES

# run_helper OUTFILE [VAR=value ...]: run the helper with PYTHONHOME removed unless given.
run_helper() {
   out=$1; shift
   env -u PYTHONHOME -u PYTHONPATH "$@" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}

# Value of the active (uncommented) python-prefix line, or empty.
prefix_value() { sed -n 's/^python-prefix[[:space:]]*=[[:space:]]*//p' "$1"; }

# in_list DIR LIST: is DIR one of the colon-separated entries?
in_list() { case ":$2:" in *":$1:"*) return 0;; *) return 1;; esac; }

check() { # check DESCRIPTION CONDITION-RESULT
   if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi
}

# A module directory: exists, contains code, has no bin/.
mkdir -p "$WORK/moddir/pkg" && echo "x = 1" > "$WORK/moddir/pkg/__init__.py"
MOD=$(cd "$WORK/moddir" && pwd -P)

# ---- 1. a sys.path directory without bin/ is kept ------------------------------------
run_helper "$WORK/out1" PYTHONPATH="$MOD" || { echo "SKIP: helper could not run: $(head -3 "$WORK/out1")"; exit 77; }
val=$(prefix_value "$WORK/out1")
in_list "$MOD" "$val"; check "module directory without bin/ is in python-prefix" $?

# ---- 2. every "Added X" note names a path that really is in python-prefix -----------
bad=0
for added in $(sed -n 's/^# NOTE: Added \(.*\) from Python discovery$/\1/p' "$WORK/out1"); do
   in_list "$added" "$val" || { echo "       note says Added $added, but it is not in python-prefix"; bad=1; }
done
check "'Added' notes agree with python-prefix" $bad

# ---- 3. a sys.path entry that does not exist never appears ---------------------------
run_helper "$WORK/out3" PYTHONPATH="$WORK/does-not-exist"
grep -q "does-not-exist" "$WORK/out3"; [ $? -ne 0 ]; check "nonexistent PYTHONPATH entry is not reported" $?

# ---- 4. a PYTHONHOME that is not a python install is still rejected ------------------
mkdir -p "$WORK/fakehome/lib/python3"
FAKE=$(cd "$WORK/fakehome" && pwd -P)
env -u PYTHONPATH PYTHONHOME="$FAKE" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out4" 2>&1
in_list "$FAKE" "$(prefix_value "$WORK/out4")"; [ $? -ne 0 ]; check "PYTHONHOME without a python binary is not in python-prefix" $?
grep -q "^# WARNING: PYTHONHOME is set to" "$WORK/out4"; check "PYTHONHOME without a python binary is warned about" $?

# ---- 5. a regular file on sys.path (a .zip or .egg) is not a prefix ----------------------
: > "$WORK/stuff.zip"
ZIP="$WORK/stuff.zip"
run_helper "$WORK/out5" PYTHONPATH="$ZIP"
in_list "$ZIP" "$(prefix_value "$WORK/out5")"; [ $? -ne 0 ]; check "a file on PYTHONPATH is not in python-prefix" $?
grep -q "^# NOTE: Skipped $ZIP from Python discovery: not a directory" "$WORK/out5"; check "a file on PYTHONPATH is reported as skipped" $?
grep -q "^# NOTE: Added $ZIP" "$WORK/out5"; [ $? -ne 0 ]; check "a file on PYTHONPATH is not claimed as added" $?

# ---- 6. the same file in PYTHONPATH twice is only reported once --------------------------
run_helper "$WORK/out6" PYTHONPATH="$ZIP:$ZIP"
[ "$(grep -c "Skipped $ZIP" "$WORK/out6")" -le 1 ]; check "a skipped file is reported once" $?

# ---- 7. a PYTHONHOME containing a space ------------------------------------------------------
# The interpreter path was pasted unquoted into a shell command, so "$WORK/py home/bin/python3"
# ran "$WORK/py" with an argument and the helper reported that running Python there had failed.
# A stand-in interpreter is used (a script that prints a prefix and one path-list entry) so the
# test does not depend on whatever Python is installed.
mkdir -p "$WORK/py home/bin" "$WORK/py home/lib"
SP=$(cd "$WORK/py home" && pwd -P)
printf '#!/bin/sh\necho "%s"\necho "%s/lib"\n' "$SP" "$SP" > "$SP/bin/python3"
chmod +x "$SP/bin/python3"
env -u PYTHONPATH PYTHONHOME="$SP" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out7" 2>&1
grep -q "^# NOTE: Found PYTHONHOME Python at $SP/bin/python3" "$WORK/out7"
check "a PYTHONHOME containing a space is run, not reported as failed" $?
grep -q "^# WARNING: PYTHONHOME is set to .* but running" "$WORK/out7"; [ $? -ne 0 ]
check "...and no 'running ... failed' warning is given for it" $?
in_list "$SP" "$(prefix_value "$WORK/out7")"; check "...and its prefix is in python-prefix" $?

# ---- 8. a discovered python whose path contains the user's or group's name is not suggested ----
# Decided 2026-12-18: a python the user installed lives under a directory carrying their name
# (home, /usr/workspace/<user>, /p/vast1/<user>, a group project directory), and its files can
# change while a job runs.  Cheap heuristic, whole path components, case-sensitive.  Applies only
# to DISCOVERED paths: an entry the user writes in spindle.conf is trusted.
# SPINDLE_CONFIG_HELPER_NAMES stands in for "the user name and group names" (test hook).
mkpy() { # mkpy DIR: a stand-in python installation whose sys.prefix is DIR
   mkdir -p "$1/bin"
   printf '#!/bin/sh\necho "%s"\n' "$1" > "$1/bin/python3"; chmod +x "$1/bin/python3"
}
mkpy "$WORK/alice/py";   PA=$(cd "$WORK/alice/py" && pwd -P)       # user name is a component
mkpy "$WORK/devgrp/py";  PG=$(cd "$WORK/devgrp/py" && pwd -P)      # group name is a component
mkpy "$WORK/other/py";   PO=$(cd "$WORK/other/py" && pwd -P)       # neither
mkpy "$WORK/alicex/py";  PX=$(cd "$WORK/alicex/py" && pwd -P)      # name only as part of a component
mkpy "$WORK/Alice/py";   PC=$(cd "$WORK/Alice/py" && pwd -P)       # different case
names8() { SPINDLE_CONFIG_HELPER_NAMES="alice:devgrp" env -u PYTHONPATH PYTHONHOME="$1" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$2" 2>&1; }

names8 "$PA" "$WORK/o8a"
in_list "$PA" "$(prefix_value "$WORK/o8a")"; [ $? -ne 0 ]; check "a python under a directory named for the user is not suggested" $?
grep -F -q "NOTE: Skipped $PA from Python discovery: the path contains \"alice\"" "$WORK/o8a"
check "...and the output says which name matched" $?
names8 "$PG" "$WORK/o8g"
in_list "$PG" "$(prefix_value "$WORK/o8g")"; [ $? -ne 0 ]; check "a python under a directory named for one of the user's groups is not suggested" $?
names8 "$PO" "$WORK/o8o"
in_list "$PO" "$(prefix_value "$WORK/o8o")"; check "a python under a directory with neither name is suggested" $?
names8 "$PX" "$WORK/o8x"
in_list "$PX" "$(prefix_value "$WORK/o8x")"; check "a name that is only part of a path component does not match" $?
names8 "$PC" "$WORK/o8c"
in_list "$PC" "$(prefix_value "$WORK/o8c")"; check "the comparison is case-sensitive" $?

# An entry the user wrote themselves is trusted, even under their own name.
cat > "$WORK/home/.spindle/spindle.conf" <<CONF
python-prefix = $PA
CONF
SPINDLE_CONFIG_HELPER_NAMES="alice:devgrp" env -u PYTHONPATH -u PYTHONHOME HOME="$WORK/home" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o8u" 2>&1
in_list "$PA" "$(prefix_value "$WORK/o8u")"; check "a python-prefix entry the user wrote is kept, even under their own name" $?
grep -F -q "WARNING: Kept $PA, but the path contains \"alice\"" "$WORK/o8u"
check "...and the output says what the helper saw" $?

# ---- 9. a python that is not on a remote filesystem is not suggested -----------------------------
# Spindle caches to avoid reading a remote filesystem, so a python on a node-local filesystem has
# no need of it.  Unproven (not shown to be remote) is excluded too: the heuristic may be wrong,
# which is accepted for this tool.  Entries the user wrote are examined and KEPT, with a WARNING
# repeating the reason, so that a spindle.conf attached to a bug report shows what was seen.
mkdir -p "$WORK/loc" "$WORK/unp" "$WORK/net"
mkpy "$WORK/loc/py"; PL=$(cd "$WORK/loc/py" && pwd -P)       # xfs: local
mkpy "$WORK/unp/py"; PU=$(cd "$WORK/unp/py" && pwd -P)       # squashfs: unproven
mkpy "$WORK/net/py"; PN=$(cd "$WORK/net/py" && pwd -P)       # under $WORK: nfs
cat > "$WORK/mounts9" <<MOUNTS
srv:/export $WORK nfs rw 0 0
local-disk $WORK/tmpd xfs rw 0 0
local-disk $WORK/loc xfs rw 0 0
image $WORK/unp squashfs ro 0 0
MOUNTS
names9() { SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts9" env -u PYTHONPATH PYTHONHOME="$1" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$2" 2>&1; }
names9 "$PL" "$WORK/o9l"
in_list "$PL" "$(prefix_value "$WORK/o9l")"; [ $? -ne 0 ]; check "a discovered python on a local filesystem is not suggested" $?
grep -F -q "NOTE: Skipped $PL from Python discovery: it is on a node-local filesystem (xfs), no need to cache" "$WORK/o9l"
check "...and the output gives the reason" $?
names9 "$PU" "$WORK/o9u"
in_list "$PU" "$(prefix_value "$WORK/o9u")"; [ $? -ne 0 ]; check "a discovered python on an unproven filesystem is not suggested" $?
grep -F -q "NOTE: Skipped $PU from Python discovery: it is not shown to be on a remote filesystem (squashfs)" "$WORK/o9u"
check "...and the output gives the reason" $?
names9 "$PN" "$WORK/o9n"
in_list "$PN" "$(prefix_value "$WORK/o9n")"; check "a discovered python on a remote filesystem is suggested" $?

# Entries the user wrote: kept, with a WARNING.
cat > "$WORK/home/.spindle/spindle.conf" <<CONF
python-prefix = $PL:$PU:$PN
CONF
SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts9" env -u PYTHONPATH -u PYTHONHOME HOME="$WORK/home" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o9c" 2>&1
v9=$(prefix_value "$WORK/o9c")
in_list "$PL" "$v9" && in_list "$PU" "$v9" && in_list "$PN" "$v9"; check "user-written python-prefix entries are all kept" $?
grep -F -q "WARNING: Kept $PL, but it is on a node-local filesystem (xfs), no need to cache" "$WORK/o9c"
check "...a local one is warned about" $?
grep -F -q "WARNING: Kept $PU, but it is not shown to be on a remote filesystem (squashfs)" "$WORK/o9c"
check "...an unproven one is warned about" $?
grep -F -q "Kept $PN, but" "$WORK/o9c"; [ $? -ne 0 ]; check "...a remote one is not" $?
rm -f "$WORK/home/.spindle/spindle.conf"

exit $fail
