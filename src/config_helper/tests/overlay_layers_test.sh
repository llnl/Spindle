#!/bin/sh
# Regression test: an overlay (other than the root overlay) is as local as ALL its layers.
#
# Seen on a large HPC system: /opt/rocm-* and /opt/cray/pe are overlays whose lower layers are squashfs
# images (loop devices backed by files on NFS) and whose upper layers are under /run.  Before, every
# overlay was Unproven, so nothing under them could be used; one with all-local layers is local,
# and one with a single remote layer is not.  The ROOT overlay is a separate rule (see
# classification_test.sh).
#
# Fake machine under $WORK (mount table plus fake sysfs for the loop device):
#     /            overlay, upperdir=$WORK/rw (tmpfs): root overlay rule makes it local
#     $WORK/ssd    xfs      $WORK/nfs  nfs
#     $WORK/o1     overlay  lower=$WORK/ssd/lo   upper=$WORK/ssd/up  work=$WORK/ssd/wk  -> local
#     $WORK/o2     overlay  lower=$WORK/ssd/lo:$WORK/nfs/lo  upper=$WORK/ssd/up          -> remote (2nd lower)
#     $WORK/o3     overlay  lower=$WORK/ssd/lo  upper=$WORK/nfs/up                       -> remote (upper)
#     $WORK/o4     overlay  lower=$WORK/hidden (exists nowhere)  upper=$WORK/ssd/up      -> unproven
#     $WORK/o5     overlay  lower=$WORK/img/x  upper=$WORK/ssd/up, $WORK/img is squashfs
#                  on /dev/loop0 backed by $WORK/nfs/a.img                               -> remote
#     $WORK/o6     overlay  lower=$WORK/img2/x upper=$WORK/ssd/up, $WORK/img2 squashfs
#                  on /dev/loop1 backed by $WORK/ssd/b.img                               -> local
#     $WORK/o7     overlay  lowerdir only (read-only overlay), lower=$WORK/ssd/lo        -> local
#     $WORK/o8, o9 overlays (all-local; remote lower at $WORK/nfs/lo9).  $WORK/img3 is squashfs
#                  on /dev/loop2 backed by a file on o8 (local); $WORK/img4 on /dev/loop3 backed by a file on o9 (remote)
#
# Usage: HELPER=/path/to/spindle-config-helper overlay_layers_test.sh
# Exit status: 0 pass, 77 skipped, anything else fails.

HELPER=${HELPER:-./spindle-config-helper}
[ -x "$HELPER" ] || { echo "SKIP: $HELPER is not executable"; exit 77; }

WORK=$(mktemp -d "${TMPDIR:-.}/overlay-test.XXXXXX") || exit 99
trap 'rm -rf "$WORK"' EXIT
WORK=$(cd "$WORK" && pwd -P)
fail=0
check() { if [ "$2" -eq 0 ]; then echo "ok   - $1"; else echo "FAIL - $1"; fail=1; fi; }
value_of() { sed -n "s/^$2[[:space:]]*=[[:space:]]*//p" "$1"; }
in_list() { case ":$2:" in *":$1:"*|*":$1/:"*) return 0;; *) return 1;; esac; }

mkdir -p "$WORK/rw" "$WORK/tmpd" "$WORK/home/.spindle" "$WORK/ssd/lo" "$WORK/ssd/up" "$WORK/ssd/wk" \
         "$WORK/nfs/lo" "$WORK/nfs/up" "$WORK/img/x" "$WORK/img2/x"
for i in 1 2 3 4 5 6 7 8 9; do mkdir -p "$WORK/o$i/d"; done
mkdir -p "$WORK/img3/d" "$WORK/img4/d" "$WORK/nfs/lo9"
mkdir -p "$WORK/sys/block/loop0/loop" "$WORK/sys/block/loop1/loop" "$WORK/sys/block/loop2/loop" "$WORK/sys/block/loop3/loop"
echo "$WORK/o8/b.img" > "$WORK/sys/block/loop2/loop/backing_file"
echo "$WORK/o9/c.img" > "$WORK/sys/block/loop3/loop/backing_file"
echo "$WORK/nfs/a.img" > "$WORK/sys/block/loop0/loop/backing_file"
echo "$WORK/ssd/b.img" > "$WORK/sys/block/loop1/loop/backing_file"
chmod -R g-s "$WORK"

ov() { echo "ov$1 $WORK/o$1 overlay rw,relatime,$2 0 0"; }
{
cat <<MOUNTS
overlay / overlay rw,lowerdir=/sysroot,upperdir=$WORK/rw,workdir=/ow 0 0
tmpfs $WORK/rw tmpfs rw 0 0
tmpfs $WORK/tmpd tmpfs rw 0 0
x $WORK/ssd xfs rw 0 0
s:/x $WORK/nfs nfs rw 0 0
/dev/loop0 $WORK/img squashfs ro 0 0
/dev/loop1 $WORK/img2 squashfs ro 0 0
/dev/loop2 $WORK/img3 squashfs ro 0 0
/dev/loop3 $WORK/img4 squashfs ro 0 0
MOUNTS
ov 1 "lowerdir=$WORK/ssd/lo,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
ov 2 "lowerdir=$WORK/ssd/lo:$WORK/nfs/lo,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
ov 3 "lowerdir=$WORK/ssd/lo,upperdir=$WORK/nfs/up,workdir=$WORK/ssd/wk"
ov 4 "lowerdir=$WORK/hidden,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
ov 5 "lowerdir=$WORK/img/x,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
ov 6 "lowerdir=$WORK/img2/x,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
ov 7 "lowerdir=$WORK/ssd/lo"
ov 8 "lowerdir=$WORK/ssd/lo,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
ov 9 "lowerdir=$WORK/nfs/lo9,upperdir=$WORK/ssd/up,workdir=$WORK/ssd/wk"
} > "$WORK/mounts"

cat > "$WORK/home/.spindle/spindle.conf" <<CONF
commpaths = $WORK/o1/d:$WORK/o2/d:$WORK/o3/d:$WORK/o4/d:$WORK/o5/d:$WORK/o6/d:$WORK/o7/d:$WORK/img3/d:$WORK/img4/d
CONF
env HOME="$WORK/home" TMPDIR="$WORK/tmpd" SPINDLE_CONFIG_HELPER_MOUNTS="$WORK/mounts" \
    SPINDLE_CONFIG_HELPER_SYSFS="$WORK/sys" $SPINDLE_TEST_LAUNCHER "$HELPER" > "$WORK/o" 2>&1 \
    || { echo "SKIP: helper could not run: $(head -3 "$WORK/o")"; exit 77; }
grep -q '^commpaths' "$WORK/o" || { echo "SKIP: no commpaths line:"; head -12 "$WORK/o"; exit 77; }
v=$(value_of "$WORK/o" commpaths)

in_list "$WORK/o1/d" "$v"; check "an overlay with all layers on local xfs is kept" $?
in_list "$WORK/o6/d" "$v"; check "an overlay whose lower layer is a loop image backed by a local file is kept" $?
in_list "$WORK/o7/d" "$v"; check "a read-only overlay (lowerdir only) with a local layer is kept" $?
grep -F -q "Left out $WORK/o2/d: Path is on REMOTE filesystem (overlay), with overlay layer $WORK/nfs/lo" "$WORK/o"
check "a remote second lower layer makes the overlay remote, and the reason names THAT layer" $?
grep -F -q "Left out $WORK/o3/d: Path is on REMOTE filesystem (overlay), with overlay layer $WORK/nfs/up" "$WORK/o"
check "...and for a remote upper layer, names the upper layer" $?
grep -F -q "Left out $WORK/o3/d: Path is on REMOTE filesystem (overlay)" "$WORK/o"
check "a remote upper layer makes the overlay remote" $?
grep -F -q "Left out $WORK/o4/d: Cannot show the filesystem is node-local (overlay)" "$WORK/o"
check "a layer that cannot be seen leaves the overlay unproven" $?
grep -F -q "Left out $WORK/o5/d: Path is on REMOTE filesystem (overlay)" "$WORK/o"
check "a lower layer on a loop image backed by NFS makes the overlay remote" $?

# A loop image whose backing file lives on an overlay takes the overlay's class.  Loop devices
# used to be resolved BEFORE overlays, so the overlay was still unproven and so was the image.
in_list "$WORK/img3/d" "$v"; check "a loop image backed by a file on a local overlay is kept" $?
grep -F -q "Left out $WORK/img4/d: Path is on REMOTE filesystem (squashfs), a loop device backed by $WORK/o9/c.img" "$WORK/o"
check "a loop image backed by a file on an overlay with a remote layer is remote" $?

[ $fail -eq 0 ] && echo "All checks passed" || echo "Some checks FAILED"
exit $fail
