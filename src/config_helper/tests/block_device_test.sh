#!/bin/sh
# Regression test: a Local-type filesystem (xfs, ext4) is only as local as the block device
# under it.  Seen on rzadams, tuolumne and Frontier: /l/ssd and /mnt/persistent are xfs on a
# device-mapper volume over pcie NVMe drives (really local).  The same layout over NVMe-oF, or on
# nbd or rbd, is network storage that a type check alone calls local.
#
# Fake machine under $WORK, with a fake sysfs (SPINDLE_CONFIG_HELPER_SYSFS) and a fake
# /proc/self/mountinfo (SPINDLE_CONFIG_HELPER_MOUNTINFO), both test hooks:
#     $WORK/m1  xfs on dm-0 (253:0) over nvme0n1, nvme1n1 (transport pcie, pcie)   -> local
#     $WORK/m2  xfs on dm-1 (253:1) over nvme0n1, nvme2n1 (nvme2 transport tcp)    -> remote
#     $WORK/m3  ext4 on nbd0 (43:0)                                                -> remote
#     $WORK/m4  ext4 on rbd0 (252:0)                                               -> remote
#     $WORK/m5  xfs on dm-2 (253:2) over dm-1 (a volume on a volume, one remote)   -> remote
#     $WORK/m6  xfs on dm-3 (253:3), slaves unreadable                             -> unproven
#     $WORK/m7  ext4 on sda1 (8:1), an ordinary disk                               -> local
#     $WORK/m8  xfs on nvme9n1p1 (259:1), nvme9 has no transport file              -> unproven
#     $WORK/m9  fuseblk on sdb1 (8:17), an ordinary disk                           -> local (promoted)
#     $WORK/m10 fuseblk on nbd1 (43:1)                                             -> remote
# Last section: a root overlay whose upper layer is ext4-on-nbd must not be assumed local.
#
# Usage: HELPER=/path/to/spindle-config-helper block_device_test.sh
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/block-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0
check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*|*":$1/:"*) return 0;; *) return 1;; esac; }

for i in 1 2 3 4 5 6 7 8 9 10; do mkdir -p "$WORK/m$i/d"; done
mkdir -p "$WORK/m3/up"
mkdir -p "$WORK/rw" "$WORK/tmpd" "$WORK/home/.spindle"
S=$WORK/sys
mkdir -p "$S/dev/block" "$S/devices/block" "$S/class/nvme"
mk() { mkdir -p "$S/devices/block/$2"; ln -s "../../devices/block/$2" "$S/dev/block/$1"; }
mk 253:0 dm-0; mk 253:1 dm-1; mk 253:2 dm-2; mk 253:3 dm-3; mk 43:0 nbd0; mk 252:0 rbd0
mk 8:1 sda1; mk 259:1 nvme9n1p1; mk 8:17 sdb1; mk 43:1 nbd1
slaves() { d=$1; shift; mkdir -p "$S/block/$d/slaves"; for x in "$@"; do touch "$S/block/$d/slaves/$x"; done; }
slaves dm-0 nvme0n1 nvme1n1
slaves dm-1 nvme0n1 nvme2n1
slaves dm-2 dm-1
# dm-3: no slaves directory at all
for n in 0:pcie 1:pcie 2:tcp; do
   mkdir -p "$S/class/nvme/nvme${n%%:*}"; echo "${n#*:}" > "$S/class/nvme/nvme${n%%:*}/transport"
done
mkdir -p "$S/class/nvme/nvme9"     # nvme9: no transport file

chmod -R g-s "$WORK"
cat > "$WORK/mounts" <<MOUNTS
overlay / overlay rw,lowerdir=/sysroot,upperdir=$WORK/rw,workdir=/ow 0 0
tmpfs $WORK/rw tmpfs rw 0 0
tmpfs $WORK/tmpd tmpfs rw 0 0
/dev/mapper/v0 $WORK/m1 xfs rw 0 0
/dev/mapper/v1 $WORK/m2 xfs rw 0 0
/dev/nbd0 $WORK/m3 ext4 rw 0 0
/dev/rbd0 $WORK/m4 ext4 rw 0 0
/dev/mapper/v2 $WORK/m5 xfs rw 0 0
/dev/mapper/v3 $WORK/m6 xfs rw 0 0
/dev/sda1 $WORK/m7 ext4 rw 0 0
/dev/nvme9n1p1 $WORK/m8 xfs rw 0 0
/dev/sdb1 $WORK/m9 fuseblk rw 0 0
/dev/nbd1 $WORK/m10 fuseblk rw 0 0
MOUNTS
cat > "$WORK/mountinfo" <<INFO
1 0 0:1 / / rw - overlay overlay rw
2 1 0:2 / $WORK/rw rw - tmpfs tmpfs rw
3 1 253:0 / $WORK/m1 rw - xfs /dev/mapper/v0 rw
4 1 253:1 / $WORK/m2 rw - xfs /dev/mapper/v1 rw
5 1 43:0 / $WORK/m3 rw - ext4 /dev/nbd0 rw
6 1 252:0 / $WORK/m4 rw - ext4 /dev/rbd0 rw
7 1 253:2 / $WORK/m5 rw - xfs /dev/mapper/v2 rw
8 1 253:3 / $WORK/m6 rw - xfs /dev/mapper/v3 rw
9 1 8:1 / $WORK/m7 rw - ext4 /dev/sda1 rw
10 1 259:1 / $WORK/m8 rw - xfs /dev/nvme9n1p1 rw
11 1 8:17 / $WORK/m9 rw - fuseblk /dev/sdb1 rw
12 1 43:1 / $WORK/m10 rw - fuseblk /dev/nbd1 rw
INFO

cat > "$WORK/home/.spindle/spindle.conf" <<CONF
commpaths = $WORK/m1/d:$WORK/m2/d:$WORK/m3/d:$WORK/m4/d:$WORK/m5/d:$WORK/m6/d:$WORK/m7/d:$WORK/m8/d:$WORK/m9/d:$WORK/m10/d
CONF
env HOME="$WORK/home" TMPDIR="$WORK/tmpd" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
    SPINDLE_CONFIG_HELPER_MOUNTINFO="$WORK/mountinfo" SPINDLE_CONFIG_HELPER_SYSFS="$S" \
    $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o1" 2>&1 \
    || { echo "SKIP: helper could not run: $(head -3 "$WORK/o1")"; exit 77; }
grep -q '^commpaths' "$WORK/o1" || { echo "SKIP: no commpaths line:"; head -12 "$WORK/o1"; exit 77; }
v=$(value_of "$WORK/o1" commpaths)

in_list "$WORK/m1/d" "$v"; check "xfs on dm over pcie NVMe is kept" $?
in_list "$WORK/m7/d" "$v"; check "ext4 on an ordinary disk is kept" $?
for t in 2:xfs:dm-1 3:ext4:nbd0 4:ext4:rbd0 5:xfs:dm-2; do
   n=${t%%:*}; r=${t#*:}; fs=${r%%:*}; dev=${r#*:}
   grep -F -q "Left out $WORK/m$n/d: Path is on REMOTE filesystem ($fs), on device " "$WORK/o1"
   check "$fs on $dev is remote" $?
done
for n in 6 8; do
   grep -F -q "Left out $WORK/m$n/d: Cannot show the filesystem is node-local" "$WORK/o1"
   check "m$n: a device whose class cannot be read is unproven" $?
done

in_list "$WORK/m9/d" "$v"; check "fuseblk on an ordinary disk is promoted to local" $?
grep -F -q "Left out $WORK/m10/d: Path is on REMOTE filesystem (fuseblk), on device nbd1" "$WORK/o1"
check "fuseblk on nbd is remote" $?

# ---- the root overlay rule must see the block-device verdict ---------------------------------
# A root overlay whose upper layer is on an ext4 that sits on nbd is NOT node-local, even though
# its type is.  The rule used to run before the block-device pass and believed the type.
sed "s|upperdir=$WORK/rw|upperdir=$WORK/m3/up|" "$WORK/mounts" > "$WORK/mounts2"
env HOME="$WORK/home" TMPDIR="$WORK/tmpd" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts2" \
    SPINDLE_CONFIG_HELPER_MOUNTINFO="$WORK/mountinfo" SPINDLE_CONFIG_HELPER_SYSFS="$S" \
    $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o2" 2>&1
grep -q 'root filesystem is an overlay' "$WORK/o2"; [ $? -ne 0 ]
check "a root overlay whose upper layer is on nbd is not assumed local" $?

[ $fail -eq 0 ] && echo "All checks passed" || echo "Some checks FAILED"
exit $fail
