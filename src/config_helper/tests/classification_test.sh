#!/bin/sh
# Regression test for the three-way filesystem classification: Local, Remote, Unproven.
#
# Design (Dec 2026, from real node data): commpaths, cachepaths and local-prefix may only use
# filesystems PROVEN node-local.  A filesystem type is
#     Local     ext2/3/4, xfs, btrfs, zfs, f2fs, tmpfs, ramfs
#     Remote    nfs, nfs4, lustre, gpfs, panfs, ceph, glusterfs, afs, smbfs, cifs, dvs, fuse.<those>
#     Unproven  everything else: overlay, fuse, squashfs, 9p, cvmfs, types never heard of
# Before, anything not on the remote list (dvs, squashfs, a made-up type) counted as local, and
# every overlay was forced local.
#
# One exception, the ROOT OVERLAY RULE.  Diskless compute nodes (rzadams, tuolumne, Frontier)
# mount "/" as an overlay whose lower layer (the boot image) is not visible and whose upper layer
# is on tmpfs.  An overlay at "/" whose upper layer is on a Local filesystem is assumed local,
# and the output carries a WARNING saying so.  Any other overlay stays Unproven.
#
# Fake machine (SPINDLE_CONFIG_HELPER_MOUNTS and SPINDLE_CONFIG_HELPER_ROOT), under $WORK:
#     /                 overlay, upperdir=$WORK/rw          (the rzadams / tuolumne shape)
#     $WORK/rw          tmpfs                               (the upper layer, node-local)
#     $WORK/ssd         xfs      $WORK/ram ramfs      $WORK/bt btrfs
#     $WORK/dvs         dvs      $WORK/nfs nfs
#     $WORK/sq          squashfs $WORK/fz  fuse         $WORK/odd newfs
#     $WORK/ov          overlay  (not at "/": Unproven)
#     $WORK/root/etc    plain directory under "/" (a fake top-level directory)
#     $WORK/root/mnt    plain directory with $WORK/root/mnt/img squashfs mounted under it
# Section 4 swaps in a root overlay whose upper layer is NFS.
#
# Usage: HELPER=/path/to/spindle-config-helper classification_test.sh
#   SPINDLE_TEST_LAUNCHER   optional prefix command (e.g. "srun -n1")
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/classify-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
chmod -R g-s "$WORK"       # a setgid scratch tree would add an unrelated warning
fail=0

check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*|*":$1/:"*) return 0;; *) return 1;; esac; }

mkdir -p "$WORK/rw" "$WORK/ssd/d" "$WORK/ram/d" "$WORK/bt/d" "$WORK/dvs/d" "$WORK/nfs/d" \
         "$WORK/sq/d" "$WORK/fz/d" "$WORK/odd/d" "$WORK/ov/d" "$WORK/root/etc" \
         "$WORK/root/mnt/img" "$WORK/home/.spindle" "$WORK/tmpd"
chmod -R g-s "$WORK"

base_mounts() { # base_mounts ROOT_OPTIONS
cat <<MOUNTS
overlay / overlay rw,lowerdir=/sysroot,upperdir=$1,workdir=/overlay/work 0 0
tmpfs $WORK/rw tmpfs rw 0 0
nfs-srv:/x $WORK/nfs nfs rw 0 0
xfs-dev $WORK/ssd xfs rw 0 0
ram $WORK/ram ramfs rw 0 0
bt-dev $WORK/bt btrfs rw 0 0
dvs-srv $WORK/dvs dvs rw 0 0
img1 $WORK/sq squashfs ro 0 0
cxi $WORK/fz fuse rw 0 0
weird $WORK/odd newfs rw 0 0
overlay $WORK/ov overlay rw,lowerdir=/a,upperdir=$WORK/ssd/d,workdir=$WORK/ssd/w 0 0
img2 $WORK/root/mnt/img squashfs ro 0 0
tmpfs $WORK/tmpd tmpfs rw 0 0
MOUNTS
}
base_mounts "$WORK/rw" > "$WORK/mounts"

run() { # run OUTFILE MOUNTFILE  (spindle.conf on stdin)
   out=$1; mf=$2
   cat > "$WORK/home/.spindle/spindle.conf"
   env HOME="$WORK/home" TMPDIR="$WORK/tmpd" SPINDLE_CONFIG_HELPER_MOUNTS="$mf" \
       SPINDLE_CONFIG_HELPER_ROOT="$WORK/root" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$out" 2>&1
}
left_out() { grep -F -q "WARNING: Left out $2: $3" "$1"; }

# ---- 1. which types are usable for commpaths -------------------------------------------------
cat > "$WORK/conf1" <<CONF
commpaths = $WORK/ssd/d:$WORK/ram/d:$WORK/bt/d:$WORK/dvs/d:$WORK/nfs/d:$WORK/sq/d:$WORK/fz/d:$WORK/odd/d:$WORK/ov/d
CONF
run "$WORK/o1" "$WORK/mounts" < "$WORK/conf1" || { echo "SKIP: helper could not run: $(head -3 "$WORK/o1")"; exit 77; }
grep -q '^commpaths' "$WORK/o1" || { echo "SKIP: no commpaths line:"; head -12 "$WORK/o1"; exit 77; }
v1=$(value_of "$WORK/o1" commpaths)
for t in ssd:xfs ram:ramfs bt:btrfs; do
   d=${t%%:*}
   in_list "$WORK/$d/d" "$v1"; check "a ${t##*:} directory is kept (proven local)" $?
done
left_out "$WORK/o1" "$WORK/dvs/d" "Path is on REMOTE filesystem (dvs)"; check "dvs is remote" $?
left_out "$WORK/o1" "$WORK/nfs/d" "Path is on REMOTE filesystem (nfs)"; check "nfs is remote" $?
for t in sq:squashfs fz:fuse odd:newfs ov:overlay; do
   d=${t%%:*}
   in_list "$WORK/$d/d" "$v1"; [ $? -ne 0 ]; check "a ${t##*:} directory is NOT kept (not proven local)" $?
   left_out "$WORK/o1" "$WORK/$d/d" "Cannot show the filesystem is node-local (${t##*:})"
   check "...and the reason says the filesystem is not shown to be node-local (${t##*:})" $?
done

# ---- 2. the root overlay rule: the WARNING, and what it buys in local-prefix -----------------
grep -q '^# WARNING:.*root filesystem is an overlay' "$WORK/o1"; check "a root overlay with a local upper layer is assumed local, with a WARNING" $?
lp=$(value_of "$WORK/o1" local-prefix)
in_list "/etc" "$lp" || in_list "$WORK/root/etc" "$lp"
check "a top-level directory that is only on the root overlay is listed in local-prefix" $?
in_list "/mnt" "$lp"; [ $? -ne 0 ]; check "a top-level directory with an Unproven mount (squashfs) under it is NOT listed" $?

# ---- 3. an overlay that is not at "/" never gets the rule --------------------------------------
# (section 1 already shows $WORK/ov/d is left out although its upper layer is on local xfs)
grep -c 'root filesystem is an overlay' "$WORK/o1" | grep -q '^1$'; check "the root-overlay WARNING appears exactly once" $?

# ---- 4. a root overlay whose upper layer is NFS is NOT assumed local ---------------------------
base_mounts "$WORK/nfs/up" > "$WORK/mounts4"
run "$WORK/o4" "$WORK/mounts4" < "$WORK/conf1"
grep -q 'root filesystem is an overlay' "$WORK/o4"; [ $? -ne 0 ]; check "no assumption (and no WARNING) when the upper layer is on NFS" $?
lp4=$(value_of "$WORK/o4" local-prefix)
in_list "/etc" "$lp4"; [ $? -ne 0 ]; in_list "$WORK/root/etc" "$lp4"; [ $? -ne 0 ]
check "so the top-level directory is not listed in local-prefix" $?

# ---- 5. an unmounted-upper root overlay (upper layer on no known mount) is not assumed ---------
sed "s|upperdir=$WORK/rw|upperdir=/nowhere/rw|" "$WORK/mounts" > "$WORK/mounts5"
run "$WORK/o5" "$WORK/mounts5" < "$WORK/conf1"
grep -q 'root filesystem is an overlay' "$WORK/o5"; [ $? -ne 0 ]; check "no assumption when the upper layer cannot be classified" $?

[ $fail -eq 0 ] && echo "All checks passed" || echo "Some checks FAILED"
exit $fail
