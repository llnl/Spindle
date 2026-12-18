#!/bin/sh
# Regression test for how spindle-config-helper builds its python-prefix line.
#
# Bug (Perlmutter, Dec 2026): discovery found two python locations, /usr (sys.prefix) and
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
# 7 a PYTHONHOME whose path contains a space; 8 writable subdirectories.
#
# Usage: HELPER=/path/to/spindle-config-helper python_prefix_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1") if the MPI build
#                           cannot be started as a singleton.
# Exit status: 0 pass, 77 skipped (no python3, or the helper cannot run), anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3 on PATH"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/pyprefix-test.XXXXXX") || exit 99
trap 'chmod -R u+w "$WORK" 2>/dev/null; rm -rf "$WORK"' EXIT
fail=0

# Discovery runs the real python3, which may live on a huge tree.  The helper scans every python
# path for writable subdirectories; keep that scan short here (scratch trees are tiny).
SPINDLE_CONFIG_HELPER_SCAN_LIMIT=300; export SPINDLE_CONFIG_HELPER_SCAN_LIMIT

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
# Read-only, like a real installation: a python path with a writable subdirectory is excluded.
mkdir -p "$WORK/moddir/pkg" && echo "x = 1" > "$WORK/moddir/pkg/__init__.py"
chmod -R a-w "$WORK/moddir"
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
chmod a-w "$SP/bin" "$SP/lib" "$SP"
env -u PYTHONPATH PYTHONHOME="$SP" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out7" 2>&1
grep -q "^# NOTE: Found PYTHONHOME Python at $SP/bin/python3" "$WORK/out7"
check "a PYTHONHOME containing a space is run, not reported as failed" $?
grep -q "^# WARNING: PYTHONHOME is set to .* but running" "$WORK/out7"; [ $? -ne 0 ]
check "...and no 'running ... failed' warning is given for it" $?
in_list "$SP" "$(prefix_value "$WORK/out7")"; check "...and its prefix is in python-prefix" $?

# ---- 8. a python path with a writable subdirectory is excluded --------------------------------
# Spindle cannot cache a python path whose subdirectories the user can write, because the files
# may change.  The scan looks at every level, not just the first, and names the directory it found.
# Layout: $WORK/pyw/{bin/python3, lib/deep/er} read-only except lib/deep/er (writable, two levels
# down); $WORK/pyr is the same with nothing writable.  Stand-in interpreters print their own prefix.
mkpy() { # mkpy DIR
   mkdir -p "$1/bin" "$1/lib/deep/er"
   printf '#!/bin/sh\necho "%s"\n' "$1" > "$1/bin/python3"; chmod +x "$1/bin/python3"
   chmod a-w "$1/lib/deep/er" "$1/lib/deep" "$1/lib" "$1/bin"
}
mkpy "$WORK/pyr"; PYR=$(cd "$WORK/pyr" && pwd -P)
mkpy "$WORK/pyw"; PYW=$(cd "$WORK/pyw" && pwd -P); chmod u+w "$PYW/lib/deep/er"
env -u PYTHONPATH PYTHONHOME="$PYR" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out8r" 2>&1
in_list "$PYR" "$(prefix_value "$WORK/out8r")"; check "a python path with no writable subdirectory is kept" $?
env -u PYTHONPATH PYTHONHOME="$PYW" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out8w" 2>&1
in_list "$PYW" "$(prefix_value "$WORK/out8w")"; [ $? -ne 0 ]
check "a python path with a writable subdirectory two levels down is left out" $?
grep -F -q "$PYW" "$WORK/out8w" && grep -F -q "Contains a writable subdirectory ($PYW/lib/deep/er); Spindle cannot cache python paths with writable subdirectories" "$WORK/out8w"
check "...and the output names the writable subdirectory and says why" $?
# The search limit: with a limit of 1 only the top directory is examined, so the writable
# subdirectory is not found; the path is kept and the output says the search was incomplete.
SPINDLE_CONFIG_HELPER_SCAN_LIMIT=1 env -u PYTHONPATH PYTHONHOME="$PYW" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out8l" 2>&1
in_list "$PYW" "$(prefix_value "$WORK/out8l")"; check "when the search limit is reached the path is kept" $?
grep -F -q "Stopped looking for writable subdirectories after 1 directories" "$WORK/out8l"
check "...and the output says the search was incomplete" $?

exit $fail
