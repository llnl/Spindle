# Root-required dlstress tests

These are kept separate from the main suite because they need root (or at
least CAP_SYS_ADMIN) to set up.  Nothing here is wired into `run_dlstress`;
each script is self-contained and prints its own native-vs-spindle diff.

Set `SPINDLE=/path/to/spindle` and `BUILD=/path/to/dlstress/build` (the
main suite must have been built first).

| script | what it needs root for |
|---|---|
| `noexec_mount.sh` | mount a tmpfs with `noexec` holding a library and an executable; natively `dlopen` of a lib on a noexec mount fails with EPERM / "failed to map segment", and `exec` fails with EACCES.  Spindle copies the file to `$TMPDIR` where it *is* executable, so behaviour may diverge. |
| `ldconfig_cache.sh` | add a directory to `/etc/ld.so.conf.d/` and run `ldconfig` so a test library is found via `ld.so.cache` (the `LA_SER_CONFIG` search flag); then remove it again. |
| `bind_mount.sh` | bind-mount the build dir to a second path so the same inode is visible under two different absolute paths (and under a path containing `libc-`); checks dedup and `/proc/self/maps` names. |
| `setuid.sh` | a setuid-root copy of a test binary: `AT_SECURE=1` makes ld.so ignore `LD_AUDIT`/`LD_PRELOAD`/`LD_LIBRARY_PATH`, so the spindle client is never loaded but the process still runs inside a spindle session; its children (fork+exec of a normal binary) then inherit the session environment. |
| `other_user.sh` | library owned by another user with mode 0640 (unreadable by us) but in a directory we can list: native dlopen says EACCES, spindle's server may answer "file not found". Also a 0111 directory owned by someone else. |
| `fs_full.sh` | a tiny (1 MiB) tmpfs as `$TMPDIR` so the spindle cache runs out of space mid-copy of a large library. |

The scripts are deliberately conservative: they create everything under a
fresh directory, use `unshare -m` where possible so mounts do not leak into
the host namespace, and undo `/etc` changes with `trap`.
