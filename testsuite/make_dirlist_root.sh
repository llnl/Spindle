#!/bin/sh
# Creates the dirlist_root fixture tree used by run_dirlist_tests() in test_driver.c.
# dirlist_root is passed to spindle as a --python-prefix, so opendir calls under
# it are served from spindle's cache.

ROOT=$1
if [ "x$ROOT" = "x" ] ; then
    echo "Usage: $0 <dirlist_root>"
    exit 1
fi

if [ -d $ROOT ] ; then
    chmod -R u+rwx $ROOT
    rm -rf $ROOT
fi

mkdir -p $ROOT/basic/subdir $ROOT/empty $ROOT/big $ROOT/names $ROOT/noread $ROOT/nosearch $ROOT/realdir/child

# basic: regular files, a subdirectory, and the symlink variants
echo "file1" > $ROOT/basic/file1.py
echo "file2" > $ROOT/basic/file2.txt
echo "sub" > $ROOT/basic/subdir/inner.py
ln -s file1.py $ROOT/basic/link_to_file
ln -s subdir $ROOT/basic/link_to_dir
ln -s noexist $ROOT/basic/dangling
ln -s loop_b $ROOT/basic/loop_a
ln -s loop_a $ROOT/basic/loop_b

# big: enough entries that glibc needs several getdents calls
i=0
while [ $i -lt 2500 ] ; do
    echo $i > $ROOT/big/entry_$i
    i=$((i+1))
done

# names: unusual names, including a 255-byte one
touch "$ROOT/names/has space" "$ROOT/names/.hidden" "$ROOT/names/-dash"
touch "$ROOT/names/`printf 'caf\303\251'`"
touch $ROOT/names/`printf 'n%.0s' $(seq 255)`

# realdir: opened through dirfd() so openat/fchdir can be checked
echo "child" > $ROOT/realdir/child/file

# link_to_realdir: opendir through a symlink to a directory
ln -s realdir $ROOT/link_to_realdir
ln -s noexist $ROOT/dangling_dir

# permission cases. Root ignores these, so the test skips them when run as root.
echo "x" > $ROOT/noread/file
echo "x" > $ROOT/nosearch/file
chmod 0311 $ROOT/noread
chmod 0000 $ROOT/nosearch

touch $ROOT/stamp
