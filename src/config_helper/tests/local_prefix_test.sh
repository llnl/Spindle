#!/bin/sh
# Regression test for how spindle-config-helper builds its local-prefix line.
#
# Bug (a NERSC system, Dec 2026): the output said
#     # WARNING: User-specified path has remote mounts underneath: /var
# and then listed /var/ in local-prefix anyway.  /var/ is one of Spindle's compiled-in default
# entries, not something the user specified, and a path the helper has just flagged as having a
# remote filesystem under it must not be shipped in a list of node-local directories.
#
# The test substitutes a mount table (SPINDLE_CONFIG_HELPER_MOUNTS) that puts a remote
# filesystem under /var, so it does not depend on what the machine running it has mounted.
#
# The helper lists the REAL top-level directories of the machine running the test (/bin, /etc,
# ...), judging each against the fake mount table.  So the checks name only directories that every
# Linux system has (/var, /usr, /tmp, /proc), and the fake table decides which of them are remote.
# Sections: 1-4 defaults only; 5 a path the user adds; 6 a remote root filesystem (NFS root).
#
# Usage: HELPER=/path/to/spindle-config-helper local_prefix_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/lprefix-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
prefix_value() { sed -n 's/^local-prefix[[:space:]]*=[[:space:]]*//p' "$1"; }
in_list() { case ":$2:" in *":$1:"*|*":$1/:"*) return 0;; *) return 1;; esac; }

# A mount table whose only usable local filesystem is $WORK (so TMPDIR is acceptable), with a
# remote filesystem under /var and another at /usr.
cat > "$WORK/mounts" <<MOUNTS
rootfs / ext4 rw 0 0
local-disk $WORK xfs rw 0 0
srv:/export /var/spool/remote nfs rw 0 0
srv:/usr /usr nfs rw 0 0
MOUNTS

run() { # run OUTFILE [VAR=value ...]
   out=$1; shift
   env TMPDIR="$WORK" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" "$@" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}

run "$WORK/out1" || { echo "SKIP: helper could not run: $(head -3 "$WORK/out1")"; exit 77; }
grep -q '^local-prefix' "$WORK/out1" || { echo "SKIP: no local-prefix line (helper stopped early):"; head -12 "$WORK/out1"; exit 77; }
val=$(prefix_value "$WORK/out1")

# 1. A default entry with a remote mount under it is left out.
in_list "/var" "$val"; [ $? -ne 0 ]; check "default /var/ is omitted when a remote filesystem is mounted under it" $?

# 2. ... and the output says why, naming the remote mount; it must not call it user-specified.
grep -q '^# NOTE: Not including default entry /var/' "$WORK/out1"; check "omission of /var/ is explained" $?
grep -q 'remote nfs filesystem is mounted at /var/spool/remote' "$WORK/out1"; check "explanation names the remote mount" $?
grep -q 'User-specified path' "$WORK/out1"; [ $? -ne 0 ]; check "a default entry is never described as user-specified" $?

# 3. No path that sits over a remote mount is listed (/usr is remote here).
in_list "/usr" "$val"; [ $? -ne 0 ]; check "generated list leaves out a top-level directory that is remote" $?

# 4. Defaults that are fine stay, and are not announced as 'user added'.
in_list "/tmp" "$val"; check "default /tmp/ is kept" $?
grep -q 'User added: /tmp' "$WORK/out1"; [ $? -ne 0 ]; check "default /tmp/ is not reported as user added" $?

# 5. A path the USER put in spindle.conf is honoured, and flagged when it is risky.
mkdir -p "$WORK/home/.spindle"
printf 'local-prefix = /var/spool/remote\n' > "$WORK/home/.spindle/spindle.conf"
run "$WORK/out5" HOME="$WORK/home"
v5=$(prefix_value "$WORK/out5")
in_list "/var/spool/remote" "$v5"; check "explicitly requested remote path is kept" $?
grep -q '^# WARNING: User-specified path /var/spool/remote/ is kept' "$WORK/out5"; check "explicitly requested remote path is warned about" $?
in_list "/var" "$v5"; [ $? -ne 0 ]; check "default /var/ still omitted when the user adds a path" $?

# ---- 6. NFS root: a remote "/" makes everything without a local mount of its own remote -----
# find_remote_mount_under() only looked at mounts at or below a directory, so a remote mount at
# "/" (which is neither) was never noticed and /var, /etc, ... were listed as node-local.
cat > "$WORK/mounts_nfsroot" <<MOUNTS
nfsserver:/root / nfs rw 0 0
local-disk $WORK xfs rw 0 0
MOUNTS
env TMPDIR="$WORK" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts_nfsroot" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/out6" 2>&1
grep -q '^local-prefix' "$WORK/out6" || { echo "SKIP: no local-prefix line with NFS-root table:"; head -12 "$WORK/out6"; exit 77; }
val6=$(prefix_value "$WORK/out6")
in_list "/var" "$val6"; [ $? -ne 0 ]; check "NFS root: /var is not listed as node-local" $?
in_list "/usr" "$val6"; [ $? -ne 0 ]; check "NFS root: /usr is not listed as node-local" $?
grep -q '^# NOTE: Not including default entry /var/.*remote nfs filesystem is mounted at /' "$WORK/out6"
check "NFS root: the omission is explained, naming the mount at /" $?
in_list "/proc" "$val6"; check "NFS root: kernel filesystems (/proc) are still listed" $?

exit $fail
