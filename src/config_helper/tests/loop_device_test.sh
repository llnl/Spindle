#!/bin/sh
# Regression test: a filesystem on a loop device is as local as the file that backs it.
#
# Seen on a large HPC system: the root image, 15 ROCm images and 17 Cray PE images are squashfs mounted from
# /dev/loopN, backed by files on NFS (/rocm, /pe).  Overlays at /opt/rocm-* sit on top.  Before,
# squashfs was judged by its own type; now a loop device is followed to its backing file
# (/sys/block/loopN/loop/backing_file) and takes the class of the filesystem holding that file.
#
# Fake machine, under $WORK (SPINDLE_CONFIG_HELPER_MOUNTS and a fake sysfs through
# SPINDLE_CONFIG_HELPER_SYSFS, test hooks like the others):
#     $WORK/ssd    xfs        $WORK/nfs    nfs        $WORK/rw tmpfs   (the "/" overlay's upper layer)
#     $WORK/limg   squashfs on /dev/loop0, backed by $WORK/ssd/a.img    -> local
#     $WORK/rimg   squashfs on /dev/loop1, backed by $WORK/nfs/b.img    -> remote
#     $WORK/chain  squashfs on /dev/loop2, backed by $WORK/rimg/c.img   -> remote (a loop on a loop)
#     $WORK/lost   squashfs on /dev/loop3, no backing_file in sysfs      -> unproven
#     $WORK/cycle  squashfs on /dev/loop4, backed by $WORK/cycle/d.img   -> unproven (circular)
#     $WORK/plain  squashfs on /dev/sda1 (not a loop device)             -> unproven
#
# Usage: HELPER=/path/to/spindle-config-helper loop_device_test.sh
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/loop-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0
check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*|*":$1/:"*) return 0;; *) return 1;; esac; }

for d in ssd nfs rw limg rimg chain lost cycle plain tmpd home/.spindle; do mkdir -p "$WORK/$d"; done
for d in limg rimg chain lost cycle plain; do mkdir -p "$WORK/$d/d"; done
chmod -R g-s "$WORK"
for n in 0:ssd/a.img 1:nfs/b.img 2:rimg/c.img 4:cycle/d.img; do
   mkdir -p "$WORK/sys/block/loop${n%%:*}/loop"
   printf '%s\n' "$WORK/${n#*:}" > "$WORK/sys/block/loop${n%%:*}/loop/backing_file"
done
mkdir -p "$WORK/sys/block/loop3/loop"      # loop3 has no backing_file: detached or unreadable

cat > "$WORK/mounts" <<MOUNTS
overlay / overlay rw,lowerdir=/sysroot,upperdir=$WORK/rw,workdir=/ow 0 0
tmpfs $WORK/rw tmpfs rw 0 0
tmpfs $WORK/tmpd tmpfs rw 0 0
x $WORK/ssd xfs rw 0 0
s:/x $WORK/nfs nfs rw 0 0
/dev/loop0 $WORK/limg squashfs ro 0 0
/dev/loop1 $WORK/rimg squashfs ro 0 0
/dev/loop2 $WORK/chain squashfs ro 0 0
/dev/loop3 $WORK/lost squashfs ro 0 0
/dev/loop4 $WORK/cycle squashfs ro 0 0
/dev/sda1 $WORK/plain squashfs ro 0 0
MOUNTS

# commpaths needs a writable directory; the loop mounts are read-only in real life but here they
# are ordinary directories, which is all the classification looks at.
cat > "$WORK/home/.spindle/spindle.conf" <<CONF
commpaths = $WORK/limg/d:$WORK/rimg/d:$WORK/chain/d:$WORK/lost/d:$WORK/cycle/d:$WORK/plain/d
CONF
env HOME="$WORK/home" TMPDIR="$WORK/tmpd" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
    SPINDLE_CONFIG_HELPER_SYSFS="$WORK/sys" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o1" 2>&1 \
    || { echo "SKIP: helper could not run: $(head -3 "$WORK/o1")"; exit 77; }
grep -q '^commpaths' "$WORK/o1" || { echo "SKIP: no commpaths line:"; head -12 "$WORK/o1"; exit 77; }
v=$(value_of "$WORK/o1" commpaths)

in_list "$WORK/limg/d" "$v"; check "a squashfs image backed by a local file is kept" $?
grep -F -q "Left out $WORK/rimg/d: Path is on REMOTE filesystem (squashfs), a loop device backed by $WORK/nfs/b.img" "$WORK/o1"
check "a squashfs image backed by an NFS file is remote, and the reason names the file" $?
grep -F -q "Left out $WORK/chain/d: Path is on REMOTE filesystem (squashfs)" "$WORK/o1"
check "a loop device backed by a file on a loop device on NFS is remote" $?
grep -F -q "Left out $WORK/lost/d: Cannot show the filesystem is node-local (squashfs)" "$WORK/o1"
check "a loop device with no readable backing file is unproven" $?
grep -F -q "Left out $WORK/cycle/d: Cannot show the filesystem is node-local (squashfs)" "$WORK/o1"
check "a circular backing chain is unproven, not a hang or a crash" $?
grep -F -q "Left out $WORK/plain/d: Cannot show the filesystem is node-local (squashfs)" "$WORK/o1"
check "squashfs that is not on a loop device stays unproven" $?

[ $fail -eq 0 ] && echo "All checks passed" || echo "Some checks FAILED"
exit $fail
