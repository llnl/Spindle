# spindle-config-helper: design notes

Audience: someone (probably us, in six months) asking "why is this function here?" or "why does
the helper do X instead of the obvious Y?".  The man page (`man/spindle-config-helper.1`) says
what the helper does for a user and is deliberately short.  This file says **how and why**, where
the limits are, and how it can go wrong.  Everything is in one source file,
`spindle-config-helper.cc`; function names below are `static` functions in it unless noted.

Contents

1. What the helper is for, and the principles behind it
2. Program flow
3. The mount table (`parse_mounts()` and friends)
4. Filesystem classification (Local / Remote / Unproven)
5. Reading and judging one path (`expand_path()`, `resolve_real_path()`, `analyze_path()`)
6. Choosing the default TMPDIR path
7. Printing one setting (`output_path_option`)
8. python-prefix
9. local-prefix
10. ssh ring test, Munge, MPI detection
11. Exit status and output conventions
12. Test hooks and the test suite
13. Interactions with known Spindle bugs
14. Limitations and ways it can go wrong
15. History: why things are the way they are
16. How to change things safely

---

## 1. Purpose and principles

Users at other sites find `spindle.conf` hard to write.  The helper inspects the machine it runs
on and prints a `spindle.conf` with commented reasons.  It only ever reads; it prints to stdout and
never edits a file.  The user is expected to read the output, edit it, and save it.  (Matt's
guidance: "If the user doesn't like that the tool didn't do what they wanted, they're free to edit
the resulting config file.")

It sets four options: `commpaths`, `cachepaths`, `python-prefix`, `local-prefix`.

Principles that explain most of the code:

**P1. Judge what Spindle will see.**  The helper must evaluate the same string Spindle will use.
Hence `expand_path()` calls Spindle's own `parse_location_noerr()` rather than re-implementing
expansion, and `resolve_real_path()` mirrors Spindle's `realize()`.  Any gap between the two lets
the helper bless a path Spindle rejects, or the reverse.  (Spindle's own sequence is
`parse_location()` -> `realize()` -> `spindle_mkdir()` in `validateCandidatePath()`,
`src/utils/parseloc.c`.  The helper reproduces the first two and deliberately does not do the
third: it must not create directories; see 5.6.)

**P2. Nothing is dropped silently.**  Every path left out, and every path kept with a doubt, gets a
comment naming it and the reason.  Severity depends on who asked for the path: a NOTE for something
the user never asked for (a compiled-in default, a discovered python path), a WARNING for something
the user did ask for, CRITICAL only if no usable configuration can be produced.  Before this rule,
a remote commpaths entry or a bad python path simply vanished and the user could not tell why.

**P3. Node-local must be proven.**  A path goes into `commpaths`, `cachepaths` or `local-prefix`
only if the helper can show it is node-local.  "Not known to be remote" is not enough.  This
replaced an earlier rule ("everything not on a short remote list is local"), which called DVS,
squashfs images mounted from NFS, and unknown types local.  Section 4 explains; the argument for
Matt is in `../../FILESYSTEM_CLASSIFICATION.md`.  The cost of a wrong "no" is performance, never
correctness.  That asymmetry is the justification for being conservative.

**P4. Run in the environment Spindle will run in.**  An environment variable that is unset when
the helper runs is assumed unset when Spindle runs, so a path using it is left out, not kept.

**P5. Test hooks, not mocks.**  The helper reads the real machine, but a handful of environment
variables substitute the mount table, mountinfo, sysfs, the root directory listing and the user and group names,
so tests can describe machines the test host is not (section 12).  They are not for users.

## 2. Program flow

`main()`:

1. Decide whether we are under MPI (`running_under_mpi()`: any of a list of launcher environment
   variables).  If so, `MPI_Init`.  A serial run is a singleton and works, with a warning.
2. Handle `-h`, `-V`, `--config-help`; any other argument starting with `-` is an error (exit 1).
   Arguments not starting with `-` are ignored.  There is intentionally no way to pass Spindle
   options on the command line (the 05 Nov 2026 feedback removed everything but help and version).
3. `gatherAllConfigInfo()` (Spindle's own library, `libconfigparse.a`) builds the merged
   configuration: compiled defaults, then system `spindle.conf`, then user `spindle.conf`.  A dummy
   application (`/bin/true`) is passed because Spindle's parser demands one.  The last argument
   `false` stops it requiring a config file to exist; this program exists to create one.  Reusing
   Spindle's parser is a project constraint ("don't keep two option parsers").
4. `parse_mounts()` builds the classified mount table (section 3, 4).  Every rank does this, but only
   rank 0 uses it.  Harmless but wasteful; kept because moving it is not worth the churn.
5. Rank 0 collects header notes: PYTHONHOME set or not, Munge, MPI/ssh.
6. If `is_mpi_job` and more than one rank, **every** rank calls `test_ssh_ring()` (it uses
   collectives, so all ranks must take part).  A single rank adds a "single node" warning; no MPI
   adds a "not executing under MPI" warning.
7. Rank 0 alone calls `generate_default_config()`, which prints the whole file.  It returns false
   only after CRITICAL; `main()` then exits 255.

Why only rank 0 prints and does python discovery: output must appear once, and discovery runs
subprocesses (`which`, python) that are pointless to repeat per rank.

## 3. The mount table

`struct MountPoint` holds: `path`, `fstype`, `device` (first field of `/proc/mounts`), `options`,
`cls` (the `FsClass`), `assumed_local` (true only for the root-overlay rule), `backing` (why the class
differs from the type's: a loop file, a block device name or an overlay layer), `avail_gb`.

`parse_mounts()` reads `/proc/mounts` (or `SPINDLE_CONFIG_HELPER_MOUNTS`) and applies, in order:

- **`decode_mount_field()`**: `/proc/mounts` writes a space, tab, newline or backslash inside a field
  as a three-digit octal escape (`\040`, `\011`, `\012`, `\134`).  Without decoding, a mount at
  `/mnt/my data` is never matched by any path, so a directory on it is judged by its parent (found
  in review: an NFS mount there was invisible).
- **Reading backwards.**  When several mounts share a mount point, the kernel uses the *last* one
  (each is mounted over the previous).  The file is read in reverse so the first entry met for a path
  is the effective one, and later (earlier-in-file) duplicates are skipped via `seen_paths`.  The
  original code let the first entry win, so NFS stacked over local was reported local.
- **`should_ignore_mount()`**: drops pseudo-filesystems that can never hold Spindle's files (proc,
  sysfs, devtmpfs, devpts, securityfs, pstore, autofs, mqueue, hugetlbfs, cgroup*, bpf*, tracefs,
  debugfs, configfs, fusectl, efivarfs, binfmt_misc, rpc_pipefs, selinuxfs) and system tmpfs mounts
  under `/run`, `/sys/fs/cgroup`, `/sys/`, `/dev/` (but **not** `/dev/shm`, a legitimate commpath).
  The later additions (tracefs onward) were added in Stage A because they appear on the real nodes
  and would otherwise be classified Unproven and make `/sys` or `/proc` look unclean.
  Note `autofs` is ignored: an automount trigger is not itself storage, but whatever is mounted
  *under* it appears as its own entry.
- **The 1 GB filter.**  A mount whose type is Local and which has under 1 GB available is dropped
  (`get_available_gb()`, `statvfs()`).  Rationale: too small for Spindle's cache.  Side effect, which
  is a known limitation (decided "ignore for now" at the 2026-12-11 meeting): a path on such a mount
  is then attributed to the *parent* mount, which may be remote.  `statvfs()` is called on the real
  path, so fake mount tables in tests cannot create a small mount.  The filter applies *only* to
  mounts that are Local by type at this point; overlays and loop mounts are Unproven here and are
  filtered later only in the sense that `avail_gb` is filled when they turn Local.
- **Sorting.**  Longest mount path first, so `find_mount_for_path()` finds the most specific mount
  with a simple scan.  This is by string length, not mount order; it is correct because a mount
  path that is a prefix of another is always shorter.
- Then the classification passes (section 4).

A deliberately missing check: the helper does not write-test a mount point.  An earlier version
dropped any local mount whose mount point failed `access(W_OK)`.  For an ordinary user `/` is never
writable, so the root mount vanished, and everything living only on `/` looked like it was on "no
known filesystem".  What matters is whether the *target path* is writable (`analyze_path()`,
`validate_tmpdir_path()`).

`find_mount_for_path()`: longest-prefix match by path component.  The root mount needs care: the
prefix test is "is the path under `mp.path + '/'`", and for `/` that would be `//`, matching nothing.
The prefix is built without doubling the slash.  This bug made every path on a node whose only
covering mount was `/` look unknown.

## 4. Filesystem classification

```
enum FsClass { FS_LOCAL, FS_REMOTE, FS_UNPROVEN };
```

Local = proven node-local.  Remote = known network-backed.  Unproven = cannot show either.  Only
Local is usable.  The reason text distinguishes the two ("remote" versus "not shown to be
node-local"), via `nonlocal_phrase()` and `backing_phrase()`, because "we know it is NFS" and "we
could not tell" call for different user reactions.

### 4.1 `classify_filesystem()`: by type

- **Local**: ext2, ext3, ext4, xfs, btrfs, zfs, f2fs, tmpfs, ramfs.
- **Remote**: nfs, nfs4, lustre, gpfs, panfs, ceph, glusterfs, afs, smbfs, cifs, **dvs**, and
  `fuse.<any of those>` by prefix.  dvs was added from real node data (it was unknown before and
  was therefore "local").
- **Unproven**: everything else, including overlay, `fuse` (plain), squashfs, 9p, cvmfs, unknown.

Notes and limits: the `fuse.` test is a *prefix* match against the remote list, so `fuse.nfs4`
matches (`fuse.nfs`) and so would any made-up `fuse.nfsXYZ`.  A `fuse.<other>` type such as
`fuse.overlayfs` (rootless podman) is Unproven.  The fuse family is never Local by type, because a
FUSE daemon can do anything, with one exception: **`fuseblk`**, a FUSE filesystem on a block device
(ntfs-3g, for example).  It is Unproven by type, but `resolve_block_devices()` (4.4) walks its
device like any other and promotes it to Local if the device is local and visible.  A plain `fuse`
mount (such as the `cxi` device nodes under `/run/cxi`, whose statfs name is also `fuseblk` but whose
`/proc/mounts` type is `fuse` and whose device is `/dev/fuse`) is not on a block device and stays
Unproven.  Remote: `fuseblk` on nbd.  Not detected: a `fuseblk` whose device is invisible stays
Unproven (the safe direction).

### 4.2 Why type alone is not enough: the passes

Real systems (mount tables collected from three diskless HPC machines, kept outside the repository) mount things
whose *type* says local but whose *contents* are remote:

- squashfs images on `/dev/loopN`, backed by files on NFS (on one system, 32 of them: ROCm and Cray PE images);
- overlays whose lower layer is such an image;
- xfs on device-mapper over NVMe (really local on those systems, but the same layout over NVMe-oF,
  nbd or rbd would be network storage).

So after `classify_filesystem()` a mount can be reclassified by walking what is underneath.  The
order in `parse_mounts()` is:

```
resolve_block_devices();      // 4.4
resolve_loop_devices();       // 4.3
apply_root_overlay_rule();    // 4.5
resolve_loop_devices();       //   again: a backing file that lives only on "/"
3 x { resolve_overlays();     // 4.6
      resolve_loop_devices(); }   //   an overlay may sit on a loop image, and a loop image may be
                                  //   backed by a file on an overlay
```

The order is meaningful (see 4.7).

### 4.3 Loop devices: `resolve_loop_devices()`, `effective_class()`

A mount whose device is `/dev/loopN` (`loop_name()`) is as local as the filesystem holding its
backing file, read from `<sysfs>/block/loopN/loop/backing_file` (`loop_backing_file()`).  The backing
file's own mount is found with `find_mount_for_path()` and its class taken, recursively, so a loop on
a file on a loop is followed (`effective_class()`, depth limit 8).

Unproven (never Local) if: sysfs has no backing file (detached, unreadable, or the process cannot
see it), the file is under no known mount, the chain is circular or exceeds depth 8, or the backing
mount is the loop mount itself.  **One system's root image is the circular case**: `/root_ro` is a
squashfs on `/dev/loop0` backed by `/root_ro_obj/...`, and `/root_ro_obj` is not visible after boot,
so only `/` covers it, which is the overlay that sits on `/root_ro`.

All results are computed before any are stored (`resolve_loop_devices()` makes two loops), so the
order of mounts in the table cannot change the answer.  Local results get `avail_gb` filled, because
the filesystem description prints it.

### 4.4 Block devices: `resolve_block_devices()`, `block_device_class()`

For a Local-by-type mount whose device is under `/dev/` (and not a loop device), the helper walks
down to the physical device:

1. `/proc/mounts` has no device numbers, so `read_mountinfo_devnums()` reads
   `/proc/self/mountinfo` (or `SPINDLE_CONFIG_HELPER_MOUNTINFO`) for the `MAJ:MIN` of each mount
   point.  Later lines shadow earlier ones.
2. `<sysfs>/dev/block/MAJ:MIN` is a symlink whose last component is the device name.  If that fails,
   `realpath()` on the device node is tried (`/dev/mapper/x` links to `../dm-N`).  If both fail the
   mount is left as its type says: we cannot see the device, and rejecting every xfs that the
   sandbox cannot introspect would be worse than trusting the type.  **That is a deliberate leniency
   and a limitation**: an invisible device is treated as Local.
3. `block_device_class(name)`:
   - `nbdN`, `rbdN`: Remote, by name.
   - `dm-N`, `mdN`: every entry in `<sysfs>/block/<name>/slaves/` must be Local (recursive, depth 8).
     A missing or empty `slaves` directory: Unproven.  The result is the worst of the slaves
     (`worse()`: Remote beats Unproven beats Local).
   - `nvmeXnY[pZ]`: `<sysfs>/class/nvme/nvmeX/transport` must read `pcie`.  Any other transport (tcp,
     rdma, fc) is Remote; an unreadable one is Unproven.  This is how NVMe-oF is caught.
   - anything else (sdX, vdX, mmcblk...): Local; the filesystem type decides.  (This is where a
     `fuseblk` mount on an ordinary disk is promoted: the walk runs for `fuseblk` as well as for
     Local-by-type mounts.)
4. If the walk finds anything other than Local, the mount is reclassified and `backing` records
   `"device <name>"`.

Not handled: **iSCSI** (a disk that looks like `sdX`).  The collected nodes have an iSCSI session
object and an `sda` but nothing mounted from it, so detection was deferred.  An iSCSI-backed xfs would
be called Local.  Detection would need the device's sysfs path to include an `iscsi_session` or
`session` component.

Verified only against fake sysfs: this sandbox mounts no xfs or ext4, so `/l/ssd` (dm over 16 pcie
NVMe) has not been seen end to end on real hardware (it is on the to-do list for a run outside the
sandbox).

### 4.5 The root overlay rule: `apply_root_overlay_rule()`

On all three collected systems `/` is an overlay:

```
/ overlay lowerdir=/sysroot,upperdir=/overlay/rw,workdir=/overlay/work     (systems A and B)
/ overlay lowerdir=/root_ro,upperdir=/rootfs.rw/upperdir                   (system C)
```

The upper layer is tmpfs; the lower layer is the boot image and is **not visible** from inside the
running system (`/sysroot` is not a mount; system C's backing file is hidden).  By the layer rule
(4.6) the root would be Unproven, and then every top-level directory with no mount of its own
(`/usr/lib64`, `/bin`, `/etc` ...) would drop out of `local-prefix` on exactly the machines the tool
is aimed at.

So there is one deliberate guess: **an overlay mounted at `/` whose `upperdir` is on a Local mount is
assumed Local**, `assumed_local` is set, and `generate_default_config()` prints a WARNING saying so.
Any other overlay with an unclassifiable layer stays Unproven.

How it works: `upperdir=` is taken from the mount options (and octal-decoded), the covering mount
is found with a scan that excludes the overlay itself, and if that mount is Local the overlay becomes
Local.  The rule runs **after** the block-device and loop passes, so the covering mount's class
already reflects what is underneath it.  (It used to run first: an upper layer on an ext4 that sat
on nbd was "Local by type", the rule believed it, and the root was assumed local over network
storage.  `block_device_test.sh` checks this.)

The risk (discussed with Matt in `FILESYSTEM_CLASSIFICATION.md`): a diskless node that mounts its
root image over NFS and uses a tmpfs upper layer looks identical, and would be misjudged Local.  The
result is `local-prefix` listing network directories, a performance loss.  None of the three
collected systems does this.  The WARNING tells the user to edit the output.

### 4.6 Overlay layers: `resolve_overlays()`, `mount_class()`, `layer_class()`, `overlay_option()`

A non-root overlay is only as local as **all** of its layers: every `lowerdir` entry (a `:`-separated
list, which can be long: system C's `/opt/cray/pe` has 17), the `upperdir` and the `workdir`.  A read-
only overlay has no upper or work layer and is judged on its lower layers alone.

`layer_class()` classifies one layer by the mount that covers it (recursively through
`mount_class()`, depth 8, so an overlay on an overlay works).  A layer covered by no mount, or only by
`/` while the directory is not visible (`stat()` fails), is Unproven.  Combination: any Remote layer
makes the overlay Remote; otherwise any Unproven layer makes it Unproven; otherwise Local.

`overlay_option()` extracts `key=` from the options string, requiring it to start at the beginning
or after a comma (so `lowerdir` does not match inside `xlowerdir`) and octal-decoding the value.

`resolve_overlays()` computes all results first, then stores them, so mount order cannot matter.
`mount_class()` also returns the **deciding layer** (the first Remote layer if any, else the first
Unproven one), which becomes `backing = "layer <dir>"` and so the "with overlay layer X" text in the
reason.  (It used to record the upper layer whatever had decided, which could name the wrong
directory.)  An all-Local overlay records no layer.

### 4.7 Pass order, and what is still not resolved

The passes depend on one another, so the order in `parse_mounts()` matters:

1. **Block devices first**, so an xfs on nbd is not Local for anything that asks about it later.
2. **Loop devices**: a squashfs image takes the class of its backing file's mount.
3. **The root overlay rule**, which needs its upper layer's mount fully resolved by 1 and 2.
4. **Loop devices again**: a backing file that lives only on `/` is now judged by the root rule.
5. **Overlays and loop devices, three rounds**: an overlay may sit on a loop image (needs the loop
   result) and a loop image may be backed by a file on an overlay (needs the overlay result).
   Classes only ever move from Unproven to Local or Remote, so repeating converges; three rounds
   cover any chain a real system has.  A longer chain, or a cycle, stays Unproven.

(Before this was fixed, the loop pass ran before overlays, so a loop image backed by a file on an
overlay was always Unproven, hiding a Remote verdict.  `overlay_layers_test.sh` has both cases.)

Still not resolved:

- A block-mount whose device the helper cannot see is left as its type says (4.4 item 2): Local for
  xfs and ext4, Unproven for `fuseblk`.
- A cycle or chain deeper than the limits (8 levels, 3 rounds) stays Unproven.

## 5. Judging one path

### 5.1 `expand_path()` and `check_variables()`

Spindle expands only `$NAME` (letters and `_`; a digit ends the name; `$NAME2` is `$NAME` + `"2"`),
treats a backslash as an escape, gives `$NUMBER` (the session id) a meaning of its own, does **not**
expand `~` or `${...}`, and keeps spaces.  `expand_path()` calls `parse_location_noerr()` with a
placeholder session number of 0 (the real one does not exist until Spindle runs; only the directory
the user named matters, since Spindle appends `/spindle.$NUMBER` itself).

`parse_location_noerr()` returns `""` both for an undefined variable and for a genuinely empty result,
so `check_variables()` runs first with the same tokenizing rule (`is_envvar_char()`) to say *why*:
unset variable versus bare `$`.  `NUMBER` is never looked up in the environment.

History: this used `wordexp()` (shell rules).  The two disagree: `~` was analyzed as the home
directory though Spindle uses a literal `~`; `$NUMBER` unset was rejected though Spindle accepts it;
a path with a space was analyzed as its first word.  Sixteen cases were later compared against
Spindle's own parser and all agree.

### 5.2 `resolve_real_path()`

Returns the absolute, symlink-free path **even if the path does not exist yet**.  `realpath()` fails
for a missing path, and commpaths/cachepaths are routinely directories Spindle has yet to create.
Returning the string unchanged in that case is wrong whenever a symlink sits in the existing part:
`commpaths = $W/local/link/newdir` (link -> NFS) was classified by the link's location and kept as
local, and Spindle would have created its sockets on NFS.  So: resolve the longest prefix that does
exist, append the missing remainder verbatim (a `..` in the remainder cannot be resolved, there is
nothing to resolve it against).  Anything asking "which filesystem is this on?" must use this
function's result, never the path as written.

Compared against Spindle's `realize()` on 16 path shapes: 15 identical; the difference is a relative
path whose first component does not exist (realize returns NULL; the helper makes it absolute).  It is
unreachable because `analyze_path()` rejects non-absolute paths first.

### 5.3 `find_writable_parent()`

Despite the name it returns the nearest **existing** ancestor, not a writable one; the caller tests
it with `access(W_OK)`.  A missing commpath is judged by this directory because Spindle creates the
rest.

### 5.4 `is_kernel_filesystem()`

`/proc`, `/sys` and `/dev` (except `/dev/shm` and below) are accepted without existence, writability
or mount checks.  The `/dev/shm` carve-out is exact: an early version excluded only the string
`/dev/shm`, so `/dev/shm/anything` matched `/dev/` and was waved through even when missing.

### 5.5 `analyze_path()` and the warning-string contract

Returns a `PathAnalysis` whose problems are warning **strings**.  `output_path_option` decides
what is critical by comparing those strings literally (`warning == "Path exists but is not writable"`,
`warning.find("REMOTE filesystem")`...).  **The wording is a contract**: change a message and the
matching test in `output_path_option` must change with it, or the problem silently stops being
treated as critical.  (Replacing this with an enum is the obvious cleanup; it was not done because the
strings double as user-visible reasons.)

For commpaths/cachepaths the checks run in this order and several return early:

1. empty; 2. unset variable / empty expansion / expansion error; 3. a leading `~` (Spindle would use
a literal directory named `~`); 4. not absolute (Spindle rejects a relative path whose first
component does not exist; this also catches `commpaths = ""`, which Spindle treats as the two-
character relative path `""`); 5. `//` in the expanded path (informational); 6. resolve; 7. kernel
filesystem shortcut; 8. existence, or for a missing path whether its nearest existing parent is
writable ("will be created" versus "parent directory is not writable"); 9. an existing path must be
writable; 10. the setgid check (5.6); 11. the mount: no mount -> "Cannot determine filesystem type";
Remote -> "Path is on REMOTE filesystem (...)"; Unproven -> "Cannot show the filesystem is
node-local (...)", each with the `backing_phrase()` suffix.

For python-prefix (`check_for_python`): must exist;
installation prefixes must contain `bin/python` or `bin/python3`; no writability check (a python path
is only read).  The mount is looked up but adds no warning; `python_doubts()` (8.4) uses it.

### 5.6 Why the helper does not replicate `spindle_mkdir()`

Spindle creates `spindle.<id>` inside each entry and then insists on exact ownership and mode.  The
helper cannot create directories to find out, so it approximates read-only.  The setgid bit was the
one place where the approximation had been wrong: a setgid parent makes the new directory mode 02700
and the old check demanded exactly 0700, so Spindle exited 255 with no message (the sandbox's work
directories are all setgid, which is how it was found).  `analyze_path()` emits
"Directory has the setgid bit set" using the entry itself if it exists, else its nearest existing
ancestor (new directories inherit the bit from there).  Spindle itself was then fixed
(`check_directory()` tolerates S_ISGID, commit b3eb224), so the helper warning is for older Spindle
and for the one remaining case, a setgid directory owned by another group (not testable in the
sandbox).  The entry is **kept**, with a WARNING: it is correct and works with a fixed Spindle, and
Spindle moves on to the next entry if one is given.

Likewise a space in a commpath crashed the pipe transport (`sscanf("%ms %ms %d %d")` split a fifo name
at the space).  Fixed in Spindle (commit a2a46f9); the helper keeps and warns.  Interesting
detail: the crash depended on the cachepath length (a ~100-character cachepath masked it), cause not
tracked down, so the BUG notes say "can crash", not "always".

## 6. Choosing the default TMPDIR path

`determine_best_path()` runs only when `commpaths` or `cachepaths` is still the compiled-in default
`$TMPDIR`.  Candidates in order: the `TMPDIR`, `TEMPDIR`, `TMP` environment variables, then `/tmp`.
Each is validated by `validate_tmpdir_path()`: exists, is a directory, is writable (a real test file
is created and removed by `test_directory_writable()`; `access()` is not trusted on some network
filesystems), and its mount is Local.  The first valid one wins.  The header says which: a "Note"
if TMPDIR itself worked, a different Note naming the variable if another supplied the path, a WARNING
if none of the variables was set or none was usable.  If even `/tmp` fails the result is empty and
`generate_default_config()` prints CRITICAL and returns false (exit 255).

Why `TMPDIR` is only the *default*: if the user configured their own commpaths/cachepaths those are
analyzed as given (section 7).  The recommended path is also the fallback when every configured entry
was rejected, with "No usable paths found, using ...".

Why a local-by-type `/tmp` can still be rejected: `/tmp` on systems A and B is a tmpfs, but on a node where it
is on an unproven overlay or an invisible root, it is correctly rejected.

## 7. Printing one setting: `output_path_option`

A lambda inside `generate_default_config()`.  For one option:

1. Take the merged value; for the `$TMPDIR` default substitute the recommended path.
2. For python-prefix, run discovery (section 8).
3. Split on `:`, analyze each entry; count empty entries (`a::b`, `:a`, `a:`) and report them,
   because dropping them silently broke P2 even though Spindle ignores them too (`strtok_r`).
   A trailing `:` needs an explicit extra count: the loop stops after passing the last colon and
   never visits the empty tail.
4. Split into good and bad by which warnings are critical.  Unexpandable paths are critical for every
   option.  Python: no bin/python (installation prefixes only), nonexistent, unwritable parent; then
   `python_doubts()` (8.4): under the user's or a group's name, or not on a remote filesystem.  A
   user-written entry with doubts is kept, with a WARNING.  Others: parent not writable, existing but unwritable, no/Remote/Unproven
   filesystem.
5. Comment on what was left out, with severity by origin: discovered python path -> NOTE "Skipped";
   compiled-in default -> NOTE "Not including default entry" (otherwise `/usr/lib/python`, which
   does not exist on most systems, would warn on every run); anything else -> WARNING "Left out".
   **Limit:** the merged value cannot tell a default entry from one the user also wrote, so a user
   entry equal to a default is treated as a default.
6. If nothing good is left and this is commpaths/cachepaths, fall back to the recommended path.
7. Comments on kept entries: setgid, "will be created", space in a commpath.
8. Describe each filesystem the kept entries are on: one line per distinct mount, naming its
   entries, in order of first appearance; a single filesystem keeps the original wording
   (`# commpaths: Local xfs filesystem, 900GB available`) for compatibility.  Entries on no known mount
   no longer occur here (they are left out), and `/proc` etc. are described as "Kernel filesystem".
9. `print_path_variable()` writes the comments then `name = value`, or `# name =` if the value is
   empty (so a commented line cannot override anything).

If every candidate is dropped and the other setting still has its default, the default recommendation
applies; if the user configured both, the setting is written commented out.  (Verified by running;
the first draft of the man page claimed otherwise.)

## 8. python-prefix

### 8.1 Discovery: `discover_python_paths()`, `query_python_paths()`

Sources: the system python (`which python3`, then `which python`) with `PYTHONHOME` temporarily
unset so the answer is the system's own; and, if `PYTHONHOME` is set, `$PYTHONHOME/bin/python3` (or
`python`).  `query_python_paths()` runs the interpreter (path single-quoted with `shell_quote()`;
a space in `PYTHONHOME` used to split the command) and prints `sys.prefix` then each `sys.path`
entry.  Entries must be absolute, exist, and be directories; files (`.zip`, `.egg`) are collected in
`non_directories` and reported as "Skipped ... not a directory", never silently.

`which` follows the user's `PATH`, which is intended: the helper runs in the environment Spindle will
run in.  `popen()` uses `sh -c`, which does not expand interactive aliases.

### 8.2 Two kinds of entry: `PythonDiscoveryResult::module_paths`

`sys.prefix` is an installation (has `bin/python*`).  The other `sys.path` entries are module
directories (`/opt/nersc/pymon`, a `site-packages`) with normally no `bin/`.  Spindle uses every
python-prefix entry as a plain path prefix selecting files to cache (`parse_python_prefixes`,
`src/client/client/client.c`), so module directories are valid entries.  Originally every entry had to
contain `bin/python*`, silently dropping module directories while still printing "Added X from
Python discovery" (seen on a NERSC system).  Module directories are now exempt from the `bin/python*`
test (only that test) and must still exist and be directories.  A directory that is `sys.prefix` for
one python but only a `sys.path` entry for another counts as an installation (`install_prefixes`).

The "Added X" note is emitted after filtering, only for paths that survived.

### 8.3 `deduplicate_paths()`

Keeps only the outermost of nested paths (if `/usr` is present, `/usr/lib/python3.9` is dropped).
Sorted by length so parents are met first.  User-configured entries are de-duplicated against
discovered ones only on an exact resolved match (a harmless leftover: a user entry nested inside a
discovered one is kept as well).

### 8.4 Not suggesting a python that probably should not be cached: `python_doubts()`

Decided at the 2026-12-18 meeting, replacing a recursive writable-subdirectory scan (history below).
Two cheap heuristics, either of which may be wrong; being wrong in the "leave it out" direction is
acceptable for this tool and its audience (dozens of users).  `python_doubts()` returns the reasons
(empty if none) for one entry; `output_path_option` decides what to do with them.

**(a) The user's or a group's name is a whole component of the path** (`current_user_names()`,
`user_name_in_path()`).  Matt's worry: a user builds their own python under their home directory (or
`/usr/workspace`, `/p/vast1` at LLNL).  Its files may be writable, or read-only now but replaced
during a run, so caching them is unsafe.  Which directories are writable is site-specific, and
digging into how `module` finds python was judged high-effort, low-reward.  A user's own python
almost always lives under a directory that carries their name or their group's; a system python
(`/usr/bin`, `/collab/usr/gapps/...`) carries neither.  `$HOME` is not special-cased: no multiuser
system has a user name that is not part of it.
- Names come from the calls underneath `whoami` and `groups`: `getpwuid(geteuid())`, and `getegid()`
  plus `getgroups()` through `getgrgid()`.  Not `$USER`: only a convention, wrong after `su`/`sudo`.
  A group id with no name (the sandbox maps its extra groups to 65534) is skipped.
- Whole components, case-sensitive.  A user named `bin` is unlucky, but `/usr/bin/python3` must not
  be excluded for everyone else; `alicex` does not match `alice`; `Alice` does not match `alice`.
- Both the resolved and the expanded path are tested.
- Test hook `SPINDLE_CONFIG_HELPER_NAMES` (`:`-separated) replaces the lookup.  Without it results
  depend on who runs the tests and where: a scratch directory under the user's home would match, and
  containers often run as root or as a user with no passwd entry.

**(b) The path is not on a remote filesystem.**  Spindle caches to avoid reading a remote filesystem
many times.  A python on a Local filesystem has no need of that ("no need to cache"); one that is
Unproven is not shown to be remote and probably does not need it either ("so it may not need
caching").  A path under no known mount counts as Unproven.  This is the one place python-prefix
consults the mount table: `analyze_path()` now looks the mount up for python entries too, adding no
warning, and `python_doubts()` reads `PathAnalysis::mount`.  `sys.path` module directories follow the
same rule as installation prefixes.  On the machine this was written on, the system anaconda tree
is on NFS and so is suggested.

**What happens to an entry depends on who asked for it** (same split as P2):
- discovered or compiled-in default entry with a doubt: **left out**, with a NOTE
  (`Skipped X from Python discovery: <reasons>`, or `Not including default entry X: <reasons>`);
  several reasons are joined with "; and ";
- an entry the **user wrote** in `spindle.conf`: examined but **kept**, with
  `WARNING: Kept X, but <reasons>`.  The scenario: a user populates `spindle.conf` wrongly, runs the
  helper, accepts the output unmodified and sends the file with a bug report.  The warning in the
  output shows what the helper saw, and which unprovable path it accepted, which is a starting point
  for diagnosing the problem.  The warning does not tell the user to edit the file: the audience is
  sophisticated and the output is already editable.  A user entry equal to a compiled-in default is
  treated as a default (the merged value cannot tell them apart).

Limits: a user or group name that is also an ordinary directory name (`users`, `local`, `python`)
excludes every path containing it.  A user's python under a neutral name on a remote filesystem is
suggested.  Nothing checks permissions.  Unproven includes plain `fuse` and anything the walks could
not resolve, so a python on a filesystem the helper cannot classify is left out.

**History.**  An earlier requirement (2026-12-11) was to scan each candidate recursively and exclude it
if any subdirectory was writable by the user (`find_writable_subdirectory()`).  It was removed at the
2026-12-18 meeting: an unlimited scan of the system anaconda tree ran for over four minutes and hung
`make check`; a 10,000-directory limit made it ~7 s per run and still only partial on big installs.
The lesson recorded here: a check that cannot finish on the tree it is meant for is worse than a
cheap heuristic.

## 9. local-prefix

`local-prefix` is a list of directories Spindle does **not** cache (they are already cheap to read).
Putting a remote directory there would stop Spindle caching exactly what it should.

### 9.1 `generate_localprefix()`

Always lists `/proc`, `/sys`, `/dev`.  Then for each top-level entry of `/` (or
`SPINDLE_CONFIG_HELPER_ROOT`), skipping dot-names and those three: find where it really is
(`resolve_real_path()`, because `/bin -> usr/bin` style links make a name remote when its target is),
skip if it is not a directory (a dangling link is skipped), skip if
`has_remote_mount_under()`, else list it under the name it has in `/`.  The list keeps the name as it
appears under `/` because that is what Spindle matches file names against.  Sorted for stable output.

### 9.2 `find_remote_mount_under()` (name is historical)

Returns the first **non-Local** (Remote or Unproven) mount affecting `prefix`:
(a) the mount *covering* the prefix, which is the NFS-root case: a remote mount at `/` is neither at
nor under `/var`, so only looking downward calls `/var` local; or (b) any non-Local mount at or below
the prefix, tested with a trailing-slash prefix so `/data` does not match a mount at `/data2`.
Bind mounts are not considered (`/proc/mounts` does not distinguish them; user decision, out of
scope).  Consequence of the three-state change: because Unproven counts here, a top-level directory
with a `fuse` mount anywhere below it is dropped.  On systems A and B that drops `/run` (the cxi device-node
mounts are type `fuse`), and on every node `/var`, `/usr`, `/etc`, `/opt`, `/g`, `/p`, `/collab` have
NFS at or under them.  This is by design: the cost is only that Spindle may cache files under them.

### 9.3 Merging with the configured value

The helper receives the **merged** value: compiled-in default
(`/var/:/tmp/:/proc/:/dev/:/sys/:$TMPDIR`) plus whatever `spindle.conf` files add (lists add across
files, unlike `commpaths`/`cachepaths`, which replace).  Defaults cannot be told from user input by
looking at the merged string, so each configured entry is classified against the compiled-in default
(`getOptionsByID()`):

- a default entry with a non-Local mount at or under it is **omitted**, with a NOTE naming the mount;
- a user entry with one is **kept**, with a WARNING (the user asked; make the risk visible);
- other user entries get "User added"; fine defaults get no comment.

Entries are expanded and resolved before the mount check, so `$TMPDIR` is checked where it really
lives.  History: the original code called everything not produced by `generate_localprefix()`
"user added", so the default `/var/` was reported as "User-specified path has remote mounts
underneath" and then shipped anyway, right after being called unsafe.  Relative or `~` entries a
user adds are written without a warning (known leftover).

## 10. ssh ring, Munge, MPI detection

**MPI detection** (`running_under_mpi()`): any of `PMI_RANK`, `PMI_SIZE`, `PMIX_RANK`,
`SLURM_PROCID`, `SLURM_NTASKS`, `FLUX_TASK_RANK`, `FLUX_JOB_SIZE`, `OMPI_COMM_WORLD_RANK`,
`MPI_LOCALRANKID`.  Environment-based so a plain run never calls `MPI_Init` and so never blocks.  A
launcher not in the list is treated as "not MPI".

**ssh ring** (`test_ssh_ring()`): `MPI_Allgather` of fixed 256-byte hostnames, each rank tests ssh to
`(rank+1) % size`, results are `MPI_Gather`ed to rank 0 as raw structs (`MPI_BYTE`; the structs have
fixed-size arrays so layout is the same on every rank of one job; this assumes a homogeneous cluster).
No rank waits on another's ssh, so there is no deadlock.  Arrays are heap vectors, and the result
buffer is allocated only on rank 0 (`all_hosts` is 256 B/rank, results ~800 B/rank; on the stack they
would overflow 8 MB at several thousand ranks).  Only rank 0 reports.

**`test_ssh_connectivity()`**: `ssh -o BatchMode=yes -o ConnectTimeout=10 -o StrictHostKeyChecking=no
-o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -- '<host>' /bin/true`.  Details that matter:

- The hostname came from another rank and goes through `popen()`'s shell, so it is single-quoted
  (`shell_quote()`) and follows `--`; a corrupt or hostile name cannot run a command or be read as an
  option.  Checked with a stand-in ssh printing its arguments.
- `StrictHostKeyChecking=no` alone would *add* keys to the user's `known_hosts` (a side effect no
  diagnostic should have), so keys go to `/dev/null`; ssh would then print "Permanently added..." on
  every run and that text would be mistaken for the failure reason, hence `LogLevel=ERROR`.
- Consequence: the test cannot notice a **changed** host key that a real ssh would refuse.  It tests
  only that a password-less login can be started.
- Failure text is classified by substring ("Permission denied", "Connection refused"...), otherwise the
  first 100 characters of ssh's output.  A failing ssh has never been exercised end to end (only the
  success path under flux with 2 and 4 ranks).

**Munge** (`check_munge_available()`): `/usr/bin/munge` must exist; unless `SANDBOX_ENGINE` is set it
is run (`munge -n`, output discarded) and must exit 0.  In the sandbox only existence is checked,
because the sandbox cannot authenticate (this is also why Spindle is configured `--enable-sec-none`
there).  Only a Munge test is required; no Spindle code is modified to narrow a failure down.

## 11. Exit status and output conventions

- 0: output produced (warnings included).  1: unknown option, or a `spindle.conf` line without `=`
  (reported by Spindle's own parser).  255: the output contains CRITICAL (no usable local filesystem
  for the default path); decided at the 2026-12-11 meeting ("-1 for critical").  A wrapper script can
  therefore tell that no usable configuration was produced.
- Comments: `# WARNING:`, `# NOTE:` / `# Note:` (both spellings exist, header lines use `Note:`),
  `# CRITICAL:`.  The header warnings come first, then one block per setting.
- An unknown option or a wrongly typed value in `spindle.conf` is **not** reported by the helper
  (exit 0, no message; real Spindle ran with exit 0 too); only a line with no `=` is an error.

## 12. Test hooks and the test suite

Environment variables, test-only:

| Variable | Replaces |
|---|---|
| `SPINDLE_CONFIG_HELPER_MOUNTS` | `/proc/mounts` |
| `SPINDLE_CONFIG_HELPER_MOUNTINFO` | `/proc/self/mountinfo` |
| `SPINDLE_CONFIG_HELPER_SYSFS` | `/sys` (loop backing files, `slaves`, nvme transport, `/sys/dev/block`) |
| `SPINDLE_CONFIG_HELPER_ROOT` | `/` when listing top-level names for local-prefix |
| `SPINDLE_CONFIG_HELPER_NAMES` | the current user and group names (python user/group heuristic) |

Why hooks and not real mounts: an ordinary user cannot mount NFS, create symlinks under `/`, or make
a loop device, and the tests must run on machines that have none of these.  The hooks make the tests
independent of the host.  What they cannot fake: `statvfs()` and `access()` read the real
filesystem, so "GB available" and writability come from the scratch directory the test made.

Test scripts (`tests/`, run by `make check`, serial harness because `scripts/test-driver` is missing
from the tree; about four minutes in the sandbox, mostly python discovery on this machine):

| Script | Covers |
|---|---|
| `python_prefix_test.sh` | module directories, "Added" notes, files on sys.path, bogus PYTHONHOME, a space in PYTHONHOME, the user/group-name heuristic (real python for sections 1-6, stand-in interpreters for 7-8) |
| `local_prefix_test.sh` | defaults versus user entries, a remote mount under `/var`, NFS root |
| `dropped_paths_test.sh` | every dropped path is reported, with the right severity |
| `unusable_paths_test.sh` | unset variable, empty value, unwritable directory, no known mount, only `/` covering, `/dev/shm` |
| `symlink_paths_test.sh` | symlink into NFS (existing and missing remainder), top-level symlinks in local-prefix |
| `mount_table_test.sh` | octal escapes, stacked mounts |
| `parse_location_test.sh` | expansion agrees with Spindle (`$NUMBER`, `$NAME2`, `~`, `${}`, relative, space) |
| `fs_description_test.sh` | one description line per filesystem |
| `exit_and_notes_test.sh` | exit 255, setgid warning, "will create", empty entries, TMPDIR note |
| `classification_test.sh` | type classes, root overlay rule |
| `loop_device_test.sh` | loop backing file, chains, cycles |
| `block_device_test.sh` | dm/nvme/nbd/rbd |
| `overlay_layers_test.sh` | per-layer overlay classification |

Conventions: each script has a header describing the fake machine, exit 77 means skip, a scratch
directory under `${TMPDIR:-.}` is removed by a trap, and `chmod -R g-s` is applied because the
workspace is setgid (which would otherwise trigger the setgid warning in unrelated checks).  Rule
for new fixes: **every fix gets a regression test that was shown to fail without the fix.**  Several
checks in each file are intentionally "controls" that pass either way and guard against over-reporting.

Spindle-side tests (not in this directory): `commpath_space_test_template.sh`,
`cmdline_synonym_test_template.sh`, `mkdir_setgid_test.c` under `testsuite/`.

## 13. Interactions with known Spindle bugs

| Spindle bug | Status | What the helper does |
|---|---|---|
| space in a commpath crashes the application | fixed upstream-in-branch (a2a46f9) | keeps the entry, WARNING |
| `--commpath`/`--cachepath` rejected on the command line | fixed (21a2077) | not relevant: the helper takes no Spindle options |
| setgid parent makes `spindle_mkdir` fail | fixed (b3eb224), except a setgid dir owned by another group | keeps the entry, WARNING |
| front end does not report application crashes | left unfixed (decided) | nothing |
| `spindle.<id>` directories are not removed | Matt's pending PR | nothing |
| `$NUMBER` always means the session id | informally deprecated; ignore | accepts `$NUMBER` |

The man page statement "fixed in current Spindle" is true only once those commits are released.

## 14. Limitations and ways it can go wrong

Classification
- Root overlay assumed local on type alone (4.5): wrong for an NFS-root diskless node with a tmpfs
  upper layer.  Mitigation: the WARNING and the editable output.
- Invisible block device -> treated Local by type (4.4).  iSCSI undetected.
- Chains deeper than the depth and round limits stay Unproven (4.7).
- Bind mounts are not recognised; a bind of an NFS directory looks like whatever the type says.
- Mount namespaces: the helper sees the namespace it runs in.  A container with its own mount
  namespace judges its own view.  (In the sandbox most of the real mount table is visible; layers
  of overlays are not.)
- The 1 GB filter attributes a small mount's paths to its parent (3).
- A filesystem is judged once, when the helper runs.

Paths
- A "will be created" path is judged by its nearest existing ancestor; if a missing component is later
  created as a symlink or mount, the verdict is stale.
- `..` in the not-yet-existing remainder is not resolved.
- Relative or `~` entries a user adds to local-prefix are written without a warning.
- The helper cannot see what `spindle_mkdir()` will do beyond the setgid case (ownership of an
  existing directory is not checked; the helper only tests writability).

python-prefix
- The heuristics (8.4) can exclude a good python (a group called `users`, or one on a filesystem the
  helper cannot classify) and suggest a bad one (a user's python under a neutral name on NFS).  They
  look at no permissions.
- A python on a remote filesystem is kept: caching it is the point.  One on a local or unproven
  filesystem is left out (8.4), which may be wrong for an unproven one.

Environment and tooling
- Python discovery uses `which` and the user's `PATH`.
- `test_ssh_ring()` assumes a homogeneous cluster (raw structs over `MPI_BYTE`), and a failing ssh has
  not been exercised.
- MPI is detected by environment variables only.
- `parse_mounts()` runs on every rank.
- Everything in `analyze_path()` that is a string compared elsewhere is fragile (5.5).

## 15. History: why things are the way they are

Roughly in order; each corresponds to a commit on branch `config_helper` and a regression test.

1. A bug report from a NERSC system (2026-12-04): `python-prefix` omitted `/opt/nersc/pymon` while the note
   said it was added.  Led to module_paths (8.2), reporting after filtering, directory-only entries.
2. Remote-list guesses: the original `is_remote_filesystem()` listed a few remote types and called
   the rest local; this was the root of the Stage A redesign.
3. local-prefix reported defaults as user input and shipped paths it had just flagged (9.3).
4. Silent drops (7, P2).  Unusable-but-kept values (unset variables, unwritable directories).
5. The root mount never matched and unwritable mount points hid their mounts (3).
6. Symlink resolution for missing paths (5.2), `/dev/shm/x` (5.4), octal escapes and stacked mounts
   (3), ssh test stack arrays and hostname quoting (10), unquoted interpreter path (8.1).
7. `wordexp()` replaced by Spindle's `parse_location_noerr()` (5.1).
8. Each of the following was decided at a meeting and implemented: exit 255 after CRITICAL (11),
   setgid warning (5.6), the three-state classification and Stage B walks (4), the python heuristics
   (user/group name, filesystem; 8.4; they replaced a recursive writable-subdirectory scan), the man
   page rewrite.
9. Real node data (three systems, called A, B and C in this document) drove the loop walk (system C's NFS-backed images), the
   `dvs` type, the root-overlay exception (all three roots are overlays with a hidden lower layer),
   and the extra ignored pseudo-filesystems.  Converting that data into anonymized test fixtures is
   shelved at the 2026-12-18 meeting: the data stays outside the repository.

Lessons worth keeping: (a) the first draft of several claims was wrong until run; read the code, then
run it; (b) a fake `rootfs` root type in the tests was convenient and became wrong once only proven
types counted (they now use ext4); (c) never `touch` a `.cc` in a build directory: an empty file
shadows the real source via VPATH and the link fails with "undefined reference to main".

## 16. How to change things safely

- **Add a local or remote filesystem type**: edit the two lists in `classify_filesystem()`, add a case
  to `classification_test.sh`, update the man page list (NODE-LOCAL FILESYSTEMS).
- **Teach the walk a new block device kind** (e.g. iSCSI): add a branch to `block_device_class()` and
  a fake-sysfs case to `block_device_test.sh`.  Keep "cannot read -> Unproven" as the default.
- **Change a warning string** in `analyze_path()`: grep for the literal in `output_path_option` and the
  tests first (5.5).
- **Add a new setting**: follow `output_path_option`'s stages; decide NOTE versus WARNING by who
  asked for the entry; make the reason visible (P2).
- **Add a test hook**: read it in one function, document it in the man page TESTING section and in
  the table in section 12.
- **Run the tests**: `make check` in the build directory (`TMPDIR` pointing at a scratch directory you
  may write; the sandbox needs `workspace-Spindle/tmp`).  Run Spindle itself with `timeout` and
  `< /dev/null`; kill stray `spindle_bootstrap` processes with a bracketed pattern.
