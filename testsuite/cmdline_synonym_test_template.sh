#!/bin/bash

# Regression test: --commpath and --cachepath, documented as synonyms for --commpaths and
# --cachepaths, must be accepted on the command line and must have the same effect.
#
# They were rejected with "(PROGRAM ERROR) Option should have been recognized!?" because their
# entries in the option table had no key of their own.  The argument parser reports an option by
# key, and the entry could not be found again from key 0.  (The message named --commpath even
# when the option given was --cachepath.)
#
# The application is /usr/bin/env, which shows where Spindle put the commpath and the cachepath
# (LDCS_COMMPATH and LDCS_CHOSEN_PARSED_CACHEPATH), so the test checks that the value was used and
# not only that the option was accepted.
#
# Runs only with the serial launcher.  Exit status: 0 pass or skipped, 1 failure.

TEST_RM="TEST_RESOURCE_MANAGER"
SPINDLE="${SPINDLE:-SPINDLE_EXEC}"

if [ "x$TEST_RM" != "xserial" ]; then
   echo "Skipping cmdline_synonym_test: only run with the serial launcher"
   exit 0
fi

# Not setgid, or Spindle cannot create spindle.<id> inside it (a separate bug).
SCRATCH=$(mktemp -d "${TMPDIR:-/tmp}/s.XXXX") || { echo "FAIL: mktemp"; exit 1; }
chmod 700 "$SCRATCH"; chmod g-s "$SCRATCH"
trap 'chmod -R u+rwx "$SCRATCH" 2>/dev/null; rm -rf "$SCRATCH"' EXIT
mkdir "$SCRATCH/comm" "$SCRATCH/cache"
chmod 700 "$SCRATCH/comm" "$SCRATCH/cache"; chmod g-s "$SCRATCH/comm" "$SCRATCH/cache"

fail=0
run_case() { # run_case DESCRIPTION COMM-OPTION CACHE-OPTION
   out=$(timeout 120 "$SPINDLE" --level=high --launcher=serial "$2=$SCRATCH/comm" "$3=$SCRATCH/cache" /usr/bin/env 2>&1)
   rc=$?
   comm=$(echo "$out" | sed -n 's/^LDCS_COMMPATH=//p')
   cache=$(echo "$out" | sed -n 's/^LDCS_CHOSEN_PARSED_CACHEPATH=//p')
   case "$comm" in "$SCRATCH"/comm/spindle.*) commok=0;; *) commok=1;; esac
   case "$cache" in "$SCRATCH"/cache/spindle.*) cacheok=0;; *) cacheok=1;; esac
   if [ $rc -eq 0 ] && [ $commok -eq 0 ] && [ $cacheok -eq 0 ]; then
      echo "ok   - $1"
   else
      echo "FAIL - $1 (exit status $rc; commpath '$comm'; cachepath '$cache'; output: $(echo "$out" | head -2 | tr '\n' ' '))"
      fail=1
   fi
}

run_case "--commpaths and --cachepaths (control)" --commpaths --cachepaths
run_case "--commpath is a synonym for --commpaths" --commpath --cachepaths
run_case "--cachepath is a synonym for --cachepaths" --commpaths --cachepath
run_case "both synonyms together" --commpath --cachepath

if [ $fail -ne 0 ]; then
   echo "cmdline_synonym_test FAILED"
   exit 1
fi
echo "cmdline_synonym_test passed"
exit 0
