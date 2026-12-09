# dlstress: dynamic-loading stress tests for Spindle

A standalone suite of programs that exercise unusual ways of locating and
loading shared libraries and executables, run both natively and under
`spindle --launcher=serial --level=high`.  A test fails when the two
transcripts differ, or when any introspection channel reveals that a loaded
object came from the spindle cache (`$TMPDIR/spindle.*`).

```
make                 # builds into ./build (BUILD=/other/path to override)
./run_dlstress       # runs everything, prints PASS/FAIL table
./run_dlstress -v t_identity t_dlerror     # selected tests, diffs inline
./run_dlstress -a    # also show the already-known leak channels (see below)
make clean
```

The build directory must be somewhere spindle relocates from (not under
`/tmp`, `/var`, `/proc`, `/dev`, `/sys`).  Transcripts and diffs are left in
`build/out/`.

Options: `-s SPINDLE` launcher path, `-b BUILD`, `-o OUTDIR`, `-x "opts"`
spindle options (default `--level=high`), `-t SECS` per-run timeout (default
90; a run that hits it is reported as a hang).

## Layout

- `common/dlstress.[ch]` — helpers used by every test: deterministic
  printing, `ds_dlopen`/`ds_handle_info`/`ds_cmp_stat`, and `ds_leakscan()`,
  which walks `/proc/self/maps` (names *and* inode column vs `stat()`),
  `/proc/self/map_files`, `dl_iterate_phdr`, `_r_debug`, `AT_EXECFN` (both
  `getauxval` and `/proc/self/auxv`), `/proc/self/{exe,cwd,comm,cmdline,stat,status}`,
  `/proc/self/fd/*`, `program_invocation_name`, `backtrace_symbols`, and
  `_dl_find_object` (glibc ≥ 2.35), printing `LEAK <tag> <channel>: <value>`.
- `common/leakcheck.c` → `libleakcheck.so`: `LD_PRELOAD` into stock binaries
  to run the scanner at exit.
- `src/t_*.c` — one program per test, each with a header comment describing
  what it stresses.  `src/lib*.c` are the fixture libraries.
- `Makefile` — builds all fixtures (hard links, symlink chains, truncated and
  corrupted ELFs, hwcaps directories, alternate `PT_INTERP`s, 0111 files,
  …).  Plain file rules, no recursion, so it can be folded into
  `testsuite/Makefile.am` later.
- `run_dlstress` — the runner.
- `root/` — tests that need root; not run by `run_dlstress`.  See
  `root/README.md`.

Tests needing newer glibc features are guarded with `DS_GLIBC_AT_LEAST()`
and `ifeq` in the Makefile so the suite builds on RHEL8 / glibc 2.28
(`statx`, `close_range`/`closefrom`, `_dl_find_object`, glibc-hwcaps
directories, `objcopy --strip-section-headers`, `-m32` all degrade
gracefully).

## Tests

| test | stresses |
|---|---|
| `t_libcname_*` | user library whose path contains `libc.`, `libc-`, `libdl.`, `libdl-` (e.g. `glibc-hwcaps/`, `my-libc-build/`, `libc.helper.so`) |
| `t_hwcaps` | same SONAME in `lib/` and `lib/glibc-hwcaps/x86-64-v{2,3,4}/`; glibc's per-CPU choice must be the one relocated |
| `t_dst` | `$LIB` / `$PLATFORM` / `${ORIGIN}` tokens in RUNPATH, in `dlopen()` strings, in `LD_LIBRARY_PATH`, and a DT_NEEDED entry containing a slash and a DST |
| `t_rpath_rpath`, `t_rpath_runpath` | 3-level dependency chain where only DT_RPATH (not DT_RUNPATH) semantics resolve the last library; both the success and the exact failure text must match |
| `t_filter` | DT_FILTER (`-F`) and DT_AUXILIARY (`-f`) filtees, including a missing auxiliary |
| `t_ldpath_odd` | empty/relative/doubled-slash/trailing-slash `LD_LIBRARY_PATH` entries re-resolved after `chdir`; relative `dlopen` paths; cwd renamed; cwd deleted |
| `t_oddnames` | `plugin.module`, `noext`, `.hidden.so`, `libfoo.so.1.2.3.bak`, `dir.so/lib.module`, names with spaces/UTF-8, `UPPER.SO`, `x.py` that is really ELF — stat/open/fopen/access vs dlopen consistency |
| `t_identity` | hard links, byte-identical copies, `dir/../dir/`, 3-deep symlink chain, same-SONAME different files; handle dedup, ctor counts, `st_nlink`, maps-vs-stat inode |
| `t_fdopen` | `dlopen` via `/proc/self/fd/N`, `/dev/fd/N`, `/proc/<pid>/fd/N`, `O_PATH` fds, `openat(dirfd)`, `/proc/self/cwd/`, `$ORIGIN` from an fd-loaded lib, inherited fd across exec |
| `t_dlmopen` | `LM_ID_NEWLM` namespaces with TLS, `$ORIGIN` deps, nested dlopen inside a namespace, per-namespace libc |
| `t_oddelf` | no section headers, 2 MiB `p_align`, 256 MiB `.bss`, sparse file, trailing garbage, fully stripped, no `PT_GNU_STACK`, RELRO, `DT_TEXTREL` |
| `t_dlflags` | `-z nodlopen`, `-z nodelete`, `-z interpose`, `-z initfirst`, `-z execstack` with a live thread, `RTLD_DEEPBIND`, LOCAL→GLOBAL promotion, `dlopen(NULL)`, dlopen of the executable itself |
| `t_ctor` | introspection from `.preinit_array`, constructors, IFUNC resolvers (eager and lazy), initial-exec TLS init, destructor that `dlopen`s during `exit()` |
| `t_dlerror` | ~35 failure modes and their exact `dlerror()` text: ENOENT/EACCES/ENOTDIR/ELOOP/ENAMETOOLONG, mode 0000/0111/0444 files and 0111/0000 dirs, text/empty/truncated/wrong-class/wrong-machine/bad-align ELF, missing NEEDED, undefined symbol/data, version mismatch, PIE/non-PIE/static exe, `-z nodlopen`, `dlmopen` bad lmid |
| `t_reexec` | 36 ways to re-exec: `execv`/`execve`/`execvp`/`execl`, `/proc/self/exe`, `fexecve` (+`O_PATH`), `execveat`, raw `SYS_execve`, `posix_spawn[p]`, `system`, `popen`, argc==0, `vfork`, double-fork, symlink/hardlink/relative/`../`/0111 to the exe, shebang (incl. `env -S`), explicit `ld.so` (`--argv0`, `--preload`, `--library-path`, `--list`), `LD_TRACE_LOADED_OBJECTS`, an executable `.so`, static and static-pie trampolines, alternate `PT_INTERP` (symlink/copy/relative) |
| `t_fileid` | for every loaded object: `stat`/`lstat`/`fstat`/`fstatat`/`statx`/`open64`/`fopen`/`O_PATH`/`openat`/`access`/`faccessat`/`euidaccess`/`realpath`/`canonicalize_file_name`/maps inode must all agree |
| `t_procstate` | `chdir("/")`, umask 0777, runtime `setenv(LD_LIBRARY_PATH)`, SIGCHLD ignored, all signals blocked, alarm storm, dlopen from a signal handler, 16 threads dlopen/dlclose + 4 fork/exec children, fork inside a ctor, ~6 MB of stack used, `RLIMIT_NOFILE=6`, closing every visible fd, sweep-closing 3..1023, `close_range`, `closefrom`, `dup2` over 3..63 |
| `t_realpath` | spindle's own `realpath()` and `readlink` interceptors: 39/40/41-deep symlink chains, loops, `..` past `/`, trailing slash, `PATH_MAX±`, symlinked cwd, `/proc/self/fd/N/..`, symlink whose *target text* contains `spindle.`, `readlink` with tiny/zero buffers, `readlinkat` with dirfd / empty path |
| `t_misc_exe` | executable with its own SONAME needed by a library, executable `.so` dlopened, libc/ld.so/libdl/libpthread/vdso by path and bare name, `LD_PRELOAD`ed lib's self-view, static-TLS exhaustion error text |
| `t_python` | `ctypes.CDLL` relative/bare/`find_library`/0111/text file, `os.stat` vs `fstat`, `samefile`, imports through symlinked dir, `.pyc`-only dir, zip, namespace package, extension module (if `Python.h` found), re-exec via `subprocess`/shebang/`env`/`multiprocessing(spawn)`/`os.execv` |
| `s_*` | stock tools: `ldd`, `LD_TRACE_LOADED_OBJECTS`, `ld.so --list/--verify`, `LD_DEBUG`, `LD_SHOW_AUXV`, `LD_WARN`, `cat /proc/self/maps`, `readlink`/`ls -l`/`stat`/`realpath` of `/proc/self/exe`, `ps`, `bash`, `perl`, `env -`, `find -exec`, `xargs`, `file`, `objdump` |

## Known leak channels (masked by default)

Two channels leak in *every* test and are already understood, so the runner
drops those lines from the diff (they are still counted in the "LEAK lines"
column; use `-a` to see them):

- `AT_EXECFN` (both `getauxval` and `/proc/self/auxv`) is the cache path.
- The process name (`/proc/self/comm`, field 2 of `/proc/self/stat`,
  `Name:` in `/proc/self/status`, so `ps`, `pgrep`, `killall`, `top`) is
  `N-spindlens-dso` instead of the program name.

Environment-variable leaks (`LD_AUDIT` etc.) are documented behaviour and
are not scanned at all.
