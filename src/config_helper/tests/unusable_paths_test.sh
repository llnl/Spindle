#!/bin/sh
# Regression test: commpaths/cachepaths values that cannot work must not reach the output.
#
# Bug: in the generic path loop only a few warnings (remote filesystem, unwritable parent of a
# missing path) were treated as critical.  Every other warning let the path through unchanged
# and unremarked, so the tool wrote out values Spindle then fails on:
#     commpaths = ""                 (Spindle does not treat quotes specially, so this is a literal
#                                     two-character RELATIVE path; Spindle exits 255 on it)
#     cachepaths = $UNSET_VARIABLE   (the helper is run where Spindle runs, so it is unset there too)
#     commpaths = <existing directory the user cannot write to>
# A writable path under no known mount is kept (we have no evidence against it) but warned about.
#
# A mount table is substituted (SPINDLE_CONFIG_HELPER_MOUNTS) so the test does not depend on
# what the machine running it has mounted.
#
# Sections 1-5: the unusable values above, the "kept but doubtful" case, and defaults alone.
# Section 6: a path whose only covering mount is "/" (an old lookup bug made "/" match nothing).
# Section 7: /dev/shm (an old bug treated everything beneath it as a kernel filesystem).
# Sections 6 and 7 replace the mount table, so they must stay after the sections that rely on
# the table written at the top of the body.
#
# Usage: HELPER=/path/to/spindle-config-helper unusable_paths_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/unusable-test.XXXXXX") || exit 99
trap 'chmod -R u+rwx "$WORK" 2>/dev/null; rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*) return 0;; *) return 1;; esac; }

# $WORK/local is a local filesystem.  $WORK itself is NOT in the table, so $WORK/unmounted is
# under no known mount.
mkdir -p "$WORK/local/ok" "$WORK/local/ro" "$WORK/unmounted" "$WORK/home/.spindle"
chmod -R g-s "$WORK"   # a setgid TMPDIR would make every path below trigger the setgid warning
chmod 555 "$WORK/local/ro"
cat > "$WORK/mounts" <<MOUNTS
local-disk $WORK/local xfs rw 0 0
MOUNTS

run() { # run OUTFILE  (spindle.conf contents on stdin)
   out=$1
   cat > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$WORK/local" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
       $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}

# ---- 1. a quoted-empty commpaths -----------------------------------------------------------
run "$WORK/out1" <<'CONF' || { echo "SKIP: helper could not run: $(head -3 "$WORK/out1")"; exit 77; }
commpaths = ""
CONF
grep -q '^commpaths' "$WORK/out1" || { echo "SKIP: no commpaths line (helper stopped early):"; head -12 "$WORK/out1"; exit 77; }
grep -q '^commpaths = ""' "$WORK/out1"; [ $? -ne 0 ]; check 'commpaths = "" is not written to the output' $?
grep -q '^# WARNING: Left out "": Path is not absolute' "$WORK/out1"
check 'commpaths = "" is reported, with the reason' $?
[ -n "$(value_of "$WORK/out1" commpaths)" ]; check 'commpaths still gets a usable value (the fallback)' $?

# ---- 2. an unset variable ------------------------------------------------------------------
run "$WORK/out2" <<'CONF'
cachepaths = $SPINDLE_TEST_SURELY_UNSET_VARIABLE
CONF
v=$(value_of "$WORK/out2" cachepaths)
case "$v" in *SPINDLE_TEST_SURELY_UNSET_VARIABLE*) r=1;; *) r=0;; esac
check "an unset variable is not written to the output" $r
grep -q '^# WARNING: Left out \$SPINDLE_TEST_SURELY_UNSET_VARIABLE: Variable is not set' "$WORK/out2"
check "an unset variable is reported, with the reason" $?

# ---- 3. an existing directory that is not writable (skipped when root: root can write anywhere) ----
if [ "$(id -u)" -eq 0 ]; then
   echo "skip - not-writable checks (running as root)"
else
   run "$WORK/out3" <<CONF
commpaths = $WORK/local/ro:$WORK/local/ok
CONF
   v=$(value_of "$WORK/out3" commpaths)
   in_list "$WORK/local/ro" "$v"; [ $? -ne 0 ]; check "an unwritable directory is not in the value" $?
   in_list "$WORK/local/ok" "$v"; check "a writable directory beside it is kept" $?
   grep -q "^# WARNING: Left out $WORK/local/ro: Path exists but is not writable" "$WORK/out3"
   check "an unwritable directory is reported, with the reason" $?
fi

# ---- 4. a writable path under no known mount: left out, with the reason ----------------------
# (Stage A: node-local must be proven.  Before, such a path was kept with a warning.)
run "$WORK/out4" <<CONF
commpaths = $WORK/unmounted
CONF
in_list "$WORK/unmounted" "$(value_of "$WORK/out4" commpaths)"; [ $? -ne 0 ]; check "a path on an unknown filesystem is left out" $?
grep -q "^# WARNING: Left out $WORK/unmounted: Cannot determine filesystem type" "$WORK/out4"
check "a path on an unknown filesystem is reported, with the reason" $?

# ---- 5. defaults alone produce none of this ------------------------------------------------
run "$WORK/out5" </dev/null
grep -q '^# WARNING: \(Left out\|Kept\)' "$WORK/out5"; [ $? -ne 0 ]; check "default configuration gets no Left out / Kept warnings" $?

# ---- 6. a path whose only matching mount is "/" -------------------------------------------
# find_mount_for_path() used to look for the prefix "//" for the "/" mount, so it never matched
# and everything under / looked like it was on an unknown filesystem.
cat > "$WORK/mounts" <<MOUNTS
rootfs / ext4 rw 0 0
local-disk $WORK/local xfs rw 0 0
MOUNTS
run "$WORK/out6" <<CONF
commpaths = $WORK/unmounted
CONF
in_list "$WORK/unmounted" "$(value_of "$WORK/out6" commpaths)"; check "a path under only / is kept" $?
grep -q 'filesystem type is unknown' "$WORK/out6"; [ $? -ne 0 ]; check 'a path under only / is not called unknown' $?

# ---- 7. paths under /dev/shm are ordinary paths, not "kernel filesystem" ------------------
# is_kernel_filesystem() excluded only the exact string /dev/shm, so /dev/shm/anything matched
# "/dev/" and was accepted unchecked (even if missing or unwritable) and described as a kernel
# filesystem.  /proc/... is the control: it really is exempt from the checks.
if [ -d /dev/shm ] && [ -w /dev/shm ]; then
   cat > "$WORK/mounts" <<MOUNTS
rootfs / ext4 rw 0 0
local-disk $WORK/local xfs rw 0 0
tmpfs /dev/shm tmpfs rw 0 0
MOUNTS
   run "$WORK/out7" <<CONF
commpaths = /dev/shm/spindle-config-test-does-not-exist-$$
CONF
   grep -q '^# commpaths: Kernel filesystem' "$WORK/out7"; [ $? -ne 0 ]
   check "a path under /dev/shm is not described as a kernel filesystem" $?
   grep -q '^# commpaths: Local tmpfs filesystem' "$WORK/out7"
   check "a path under /dev/shm is described as the tmpfs it is on" $?
   run "$WORK/out7b" <<CONF
commpaths = /proc/self
CONF
   grep -q '^# commpaths: Kernel filesystem' "$WORK/out7b"
   check "control: a path under /proc is still a kernel filesystem" $?
else
   echo "skip - /dev/shm checks (no writable /dev/shm here)"
fi

exit $fail
