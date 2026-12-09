/*
 * Shared helpers for the dlstress tests.
 *
 * Tests print a deterministic transcript to stdout.  The runner executes each
 * test natively and under spindle and diffs the transcripts, so anything a test
 * prints must be stable across runs (no raw pointers, pids, inodes or
 * timestamps).  Use ds_cmp()/ds_eq() style helpers to print comparisons
 * instead of raw values.
 *
 * ds_leakscan() walks every introspection channel we know of and prints a
 * "LEAK <channel>: <value>" line for anything that references the spindle
 * cache.  A native run never prints LEAK lines, so a leak shows up as a diff.
 */
#ifndef DLSTRESS_H
#define DLSTRESS_H

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifndef BUILDDIR
#error "BUILDDIR must be defined to the absolute path of the dlstress build directory"
#endif

#define DS_GLIBC_AT_LEAST(maj, min) \
   (__GLIBC__ > (maj) || (__GLIBC__ == (maj) && __GLIBC_MINOR__ >= (min)))

/* Call first thing in main(): line-buffers stdout so output from children
   and from constructors interleaves identically in both runs. */
void ds_init(int argc, char **argv);

/* Returns non-zero if s looks like a path into the spindle cache. */
int ds_is_cache_path(const char *s);

/* Print "label: value", or "label: (null)" */
void ds_print(const char *label, const char *value);

/* Print "label: value" but replace any spindle cache path with the literal
   string so the diff shows it (same as ds_print, exists for readability). */
#define ds_path(label, p) ds_print(label, p)

/* Print "label: errno=EXXX" using the symbolic name when known. */
void ds_errno(const char *label, int err);

/* Print "label: same" / "label: different" for two stat results */
void ds_cmp_stat(const char *label, const struct stat *a, const struct stat *b);

/* Print the result of dlopen: "label: ok" or "label: error: <dlerror>" */
void *ds_dlopen(const char *label, const char *path, int flags);

/* Print the l_name and RTLD_DI_ORIGIN for a handle */
void ds_handle_info(const char *label, void *handle);

/* Print Dl_info.dli_fname for an address */
void ds_dladdr(const char *label, const void *addr);

/* Run every leak scanner, printing LEAK lines prefixed with tag. */
void ds_leakscan(const char *tag);

/* Individual scanners (also run by ds_leakscan) */
void ds_scan_maps(const char *tag);
void ds_scan_map_files(const char *tag);
void ds_scan_phdr(const char *tag);
void ds_scan_rdebug(const char *tag);
void ds_scan_auxv(const char *tag);
void ds_scan_proc(const char *tag);
void ds_scan_fds(const char *tag);
void ds_scan_invocation(const char *tag);
void ds_scan_backtrace(const char *tag);
void ds_scan_find_object(const char *tag);

/* Build "BUILDDIR/rel" into a static buffer (rotates through 8 buffers) */
const char *ds_bpath(const char *rel);

/* Read a whole file into a malloc'd buffer; returns length or -1 */
long ds_read_file(const char *path, char **out);

/* Reads /proc/self/maps and prints "label: mapped" or "label: not mapped"
   for the given path, plus "label: inode matches" / "label: inode differs" */
void ds_check_mapped(const char *label, const char *path);

/* Hex of a byte range as a short stable fingerprint (first 8 bytes of a 64-bit FNV). */
unsigned long ds_fnv(const void *p, size_t n);

#endif
