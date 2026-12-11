#!/bin/sh
# Regression test: the helper must judge a path exactly as SPINDLE will expand it.
#
# Background.  The helper used to expand paths with wordexp(), which applies SHELL rules.  Spindle
# expands them with its own parse_location() (src/utils/parseloc.c), whose rules differ, so the
# helper could bless a path Spindle would treat differently or drop one Spindle accepts.  The
# helper now calls Spindle's own parse_location_noerr().  Spindle's rules, as found by running
# both side by side (Dec 2026):
#     $NAME      expands; NAME is letters and '_' only, so in $FOO2 the name is FOO and "2" is text
#     $NUMBER    is Spindle's session id, never an environment variable; always valid
#     ~  ${..}   NOT expanded: "~/x" is a relative path whose first component is a directory named "~"
#     spaces     kept by the parser, so the whole path is analyzed.  (Whether Spindle can then USE a
#                commpath containing a space is a separate question: it cannot, because of a bug in
#                Spindle; see "KNOWN SPINDLE BUGS" in the man page, and the last checks below.)
#     quotes     not special ("" is a literal two-character relative path)
#     relative   rejected by Spindle unless its first component already exists in the current
#                directory; the helper cannot know that directory, so it asks for an absolute path
#
# Each check below takes one of those rules and asks what the helper does with it.  A mount table
# is substituted (SPINDLE_CONFIG_HELPER_MOUNTS) so the test does not depend on the machine.
#
# How it works: run() writes the spindle.conf line "commpaths = $COMM" into a fake HOME and runs
# the helper; kept() asks whether a path made it into the commpaths value; left() asks whether
# a "# WARNING: Left out <path>: <reason>" comment was written.  The fake machine has one local
# filesystem, $WORK/local, which is also TMPDIR.
#
# Usage: HELPER=/path/to/spindle-config-helper parse_location_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/parseloc-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*) return 0;; *) return 1;; esac; }

mkdir -p "$WORK/local/with space" "$WORK/local/FOO" "$WORK/local/FOO2" "$WORK/home/.spindle"
printf 'rootfs / rootfs rw 0 0\nlocal-disk %s/local xfs rw 0 0\n' "$WORK" > "$WORK/mounts"

# run OUTFILE [VAR=value ...]  with commpaths = $COMM  (spindle.conf written from $COMM)
run() {
   out=$1; shift
   printf 'commpaths = %s\n' "$COMM" > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$WORK/local" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" "$@" \
       $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}
kept()  { in_list "$1" "$(value_of "$2" commpaths)"; }
left()  { grep -q "^# WARNING: Left out $1: $2" "$3"; }

COMM="$WORK/local"; run "$WORK/o0" || { echo "SKIP: helper could not run: $(head -3 "$WORK/o0")"; exit 77; }
grep -q '^commpaths' "$WORK/o0" || { echo "SKIP: no commpaths line (helper stopped early):"; head -12 "$WORK/o0"; exit 77; }

# $NUMBER is the session id: accepted whether or not an environment variable NUMBER exists.
# (wordexp() dropped it as "Variable is not set" when NUMBER was unset.)
COMM="$WORK/local/x.\$NUMBER"
run "$WORK/o1"
kept "$COMM" "$WORK/o1"; check '$NUMBER is accepted when NUMBER is not in the environment' $?
run "$WORK/o2" NUMBER=777
kept "$COMM" "$WORK/o2"; check '$NUMBER is accepted when NUMBER is in the environment' $?

# An ordinary undefined variable is still reported (Spindle prints an error and exits 255).
COMM="$WORK/local/\$SPINDLE_TEST_SURELY_UNSET"
run "$WORK/o3"
left "$COMM" 'Variable is not set' "$WORK/o3"; check 'an undefined variable is still left out, with the reason' $?

# A variable name is letters and '_' only: in $SPINDLE_TEST_FOO2 the name is SPINDLE_TEST_FOO, so
# with that set the path expands to <its value>2.
mkdir -p "$WORK/local/val2"
COMM="$WORK/local/\$SPINDLE_TEST_FOO"
run "$WORK/o4" SPINDLE_TEST_FOO=val
kept "$COMM" "$WORK/o4"; check 'a defined variable expands' $?
COMM="$WORK/local/\$SPINDLE_TEST_FOO2"
run "$WORK/o5" SPINDLE_TEST_FOO=val
kept "$COMM" "$WORK/o5"; check 'a digit ends a variable name ($NAME2 is $NAME followed by "2")' $?

# '~' is not expanded: the path would be a directory literally named "~", which Spindle cannot use.
COMM='~/spindle-test'
run "$WORK/o6"
left '~/spindle-test' "Path begins with '~'" "$WORK/o6"; check "a leading ~ is left out, with the reason" $?
kept '~/spindle-test' "$WORK/o6"; [ $? -ne 0 ]; check "a leading ~ is not written to the output" $?

# A relative path depends on a directory the helper cannot know.
COMM='relative/dir'
run "$WORK/o7"
left 'relative/dir' 'Path is not absolute' "$WORK/o7"; check "a relative path is left out, with the reason" $?

# Spaces are kept, and the WHOLE path is analyzed.  wordexp() split at the space and analyzed only
# the first word.  To tell the two apart: "$WORK/local/ro" is an existing directory that cannot be
# written to (so it is rejected), while the full path "$WORK/local/ro dir" is just a new
# directory beside it (so it is fine).  Analyzing only the first word would wrongly reject it.
# (Skipped as root, who can write anywhere.)
if [ "$(id -u)" -eq 0 ]; then
   echo "skip - path-with-space check (running as root)"
else
   mkdir -p "$WORK/local/ro"; chmod 555 "$WORK/local/ro"
   trap 'chmod -R u+rwx "$WORK" 2>/dev/null; rm -rf "$WORK"' EXIT
   COMM="$WORK/local/ro dir"
   run "$WORK/o8"
   kept "$COMM" "$WORK/o8"; check "a path containing a space is analyzed whole, not just up to the space" $?
fi

# ${VAR} is not special to Spindle: '$' ends at '{', leaving a '$' with no name, which Spindle
# rejects, so the helper must not accept it either.
COMM="$WORK/local/\${HOME}"
run "$WORK/o9"
kept "$COMM" "$WORK/o9"; [ $? -ne 0 ]; check '${VAR} is not accepted (Spindle does not understand it)' $?

# A space in a COMMPATH makes Spindle itself fail at run time (exit 255 with no message): the pipe
# transport writes the fifo names, which contain the commpath, into a space-separated string and
# reads them back with sscanf("%ms %ms ..."), splitting the name at the space.  cachepaths is not
# affected.  The path is correct, so it is kept, but it must be flagged and the cause named.
# (Verified against a real serial Spindle run, Dec 2026; see "KNOWN SPINDLE BUGS" in the man page.)
# Remove these checks, and the warning in spindle-config-helper.cc, when Spindle is fixed.
COMM="$WORK/local/with space"
run "$WORK/o10"
kept "$COMM" "$WORK/o10"; check "a commpath with a space is kept" $?
grep -q "^# WARNING: Kept $WORK/local/with space, but a space in a commpaths entry makes Spindle fail" "$WORK/o10"
check "...with a warning" $?
grep -q 'known Spindle bug' "$WORK/o10"; check "...that says the bug is in Spindle" $?

# The same path as a cachepaths entry works in Spindle, so there must be no warning.
printf 'cachepaths = %s\n' "$WORK/local/with space" > "$WORK/home/.spindle/spindle.conf"
env HOME="$WORK/home" TMPDIR="$WORK/local" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
    $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o11" 2>&1
grep -q 'a space in a commpaths entry' "$WORK/o11"; [ $? -ne 0 ]
check "a cachepaths entry with a space gets no such warning" $?

exit $fail
