#!/bin/bash

# Regression test: a space in a commpaths entry must not break Spindle.
#
# The pipe transport passes the application a connection string made of the two fifo names, which
# live under the commpath, followed by two file descriptors.  The names were separated by a
# space and read back with sscanf("%ms %ms %d %d"), so a commpath containing a space was split
# in two, the read returned 2 instead of 4, and the application crashed at start-up.  Spindle
# then exited 255 without printing anything.  The fields are now separated by ':', which cannot
# appear in a commpath (':' separates the entries of the list).
#
# Runs only with the serial launcher, where one spindle command is enough to reproduce it.
# Exit status: 0 pass or skipped, 1 failure.

TEST_RM="TEST_RESOURCE_MANAGER"
SPINDLE="${SPINDLE:-SPINDLE_EXEC}"

if [ "x$TEST_RM" != "xserial" ]; then
   echo "Skipping commpath_space_test: only run with the serial launcher"
   exit 0
fi

# The scratch directory must not be setgid: Spindle creates spindle.<id> inside it and insists on
# mode 0700, which a directory that inherits the setgid bit does not get (a separate bug).
#
# It is created under $TMPDIR (or /tmp), not under the build directory, on purpose.  Without the
# fix, the application crashed only when the cachepath was short; with the same space in the
# commpath, a cachepath of about 100 characters or more ran fine (observed, cause not tracked
# down).  A build directory is usually that long, so the test would pass with the bug present.
# Keep these paths short.
SCRATCH=$(mktemp -d "${TMPDIR:-/tmp}/c.XXXX") || { echo "FAIL: mktemp"; exit 1; }
chmod 700 "$SCRATCH"; chmod g-s "$SCRATCH"
trap 'chmod -R u+rwx "$SCRATCH" 2>/dev/null; rm -rf "$SCRATCH"' EXIT
if [ ${#SCRATCH} -gt 70 ]; then
   echo "Skipping commpath_space_test: $SCRATCH is too long to reproduce the bug; set TMPDIR to a shorter directory"
   exit 0
fi

mkdir "$SCRATCH/with space" "$SCRATCH/plain" "$SCRATCH/cache"
chmod 700 "$SCRATCH/with space" "$SCRATCH/plain" "$SCRATCH/cache"
chmod g-s "$SCRATCH/with space" "$SCRATCH/plain" "$SCRATCH/cache"

fail=0
run_case() { # run_case DESCRIPTION COMMPATH
   out=$(timeout 120 "$SPINDLE" --level=high --launcher=serial --commpaths="$2" \
            --cachepaths="$SCRATCH/cache" /bin/echo hello 2>&1)
   rc=$?
   if [ $rc -eq 0 ] && [ "$out" = "hello" ]; then
      echo "ok   - $1"
   else
      echo "FAIL - $1 (exit status $rc, output: '$out')"
      fail=1
   fi
}

run_case "commpath without a space (control)" "$SCRATCH/plain"
run_case "commpath with a space" "$SCRATCH/with space"
run_case "control: a space in a later entry, which is never used" "$SCRATCH/plain:$SCRATCH/with space"

if [ $fail -ne 0 ]; then
   echo "commpath_space_test FAILED"
   exit 1
fi
echo "commpath_space_test passed"
exit 0
