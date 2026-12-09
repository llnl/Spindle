/*
 * File identity consistency for loaded libraries and the executable.
 *
 * For each object currently loaded (walk the link map), compare:
 *   stat(path)              -- intercepted
 *   lstat(path)             -- intercepted
 *   fstat(open(path))       -- open intercepted, fstat intercepted
 *   fstatat(AT_FDCWD, path) -- NOT intercepted
 *   fstatat(dirfd, base)    -- NOT intercepted
 *   statx(path)             -- NOT intercepted (glibc >= 2.28)
 *   /proc/self/maps inode   -- rewritten by spindle
 *   name_to_handle_at       -- NOT intercepted (filesystem handle encodes inode)
 *   access()/faccessat()    -- NOT intercepted
 *   euidaccess()            -- NOT intercepted
 *   open(O_PATH)+fstat      -- open intercepted, O_PATH semantics
 *   openat(AT_FDCWD)        -- NOT intercepted
 *   fopen+fileno+fstat      -- fopen intercepted
 *   fopen64/open64          -- intercepted
 *   realpath()              -- intercepted (spindle's own implementation)
 *   canonicalize_file_name  -- glibc wrapper for realpath; is it hooked?
 *
 * Everything must agree with everything else, as it trivially does natively.
 * Only the spindle run can produce "different" lines, so they show as diffs.
 */
#include "dlstress.h"
#include <libgen.h>

#if DS_GLIBC_AT_LEAST(2, 28)
#include <sys/sysmacros.h>
#define HAVE_STATX 1
#endif

static void check(const char *path)
{
   struct stat s_stat, s_lstat, s_fstat, s_fstatat, s_dirfd, s_opath, s_openat, s_fopen, s_open64;
   int fd, dfd, r;
   char *dup1 = strdup(path), *dup2 = strdup(path);
   char *dir = dirname(dup1), *base = basename(dup2);
   char rp[4096], *cfn;
   const char *b = strrchr(path, '/');
   printf("== %s\n", b ? b + 1 : path);

   if (stat(path, &s_stat) != 0) { ds_errno("  stat", errno); goto out; }
   if (lstat(path, &s_lstat) == 0) ds_cmp_stat("  stat vs lstat", &s_stat, &s_lstat);
   fd = open(path, O_RDONLY);
   if (fd >= 0 && fstat(fd, &s_fstat) == 0) { ds_cmp_stat("  stat vs fstat(open)", &s_stat, &s_fstat); close(fd); }
   if (fstatat(AT_FDCWD, path, &s_fstatat, 0) == 0) ds_cmp_stat("  stat vs fstatat(AT_FDCWD)", &s_stat, &s_fstatat);
   dfd = open(dir, O_RDONLY | O_DIRECTORY);
   if (dfd >= 0 && fstatat(dfd, base, &s_dirfd, 0) == 0) ds_cmp_stat("  stat vs fstatat(dirfd)", &s_stat, &s_dirfd);
   if (dfd >= 0) { int ofd = openat(dfd, base, O_RDONLY); if (ofd >= 0 && fstat(ofd, &s_openat) == 0) { ds_cmp_stat("  stat vs fstat(openat dirfd)", &s_stat, &s_openat); close(ofd); } close(dfd); }
   fd = open(path, O_PATH);
   if (fd >= 0 && fstat(fd, &s_opath) == 0) { ds_cmp_stat("  stat vs fstat(O_PATH)", &s_stat, &s_opath); close(fd); }
   fd = openat(AT_FDCWD, path, O_RDONLY);
   if (fd >= 0 && fstat(fd, &s_openat) == 0) { ds_cmp_stat("  stat vs fstat(openat AT_FDCWD)", &s_stat, &s_openat); close(fd); }
   { FILE *f = fopen(path, "r"); if (f) { if (fstat(fileno(f), &s_fopen) == 0) ds_cmp_stat("  stat vs fstat(fopen)", &s_stat, &s_fopen); fclose(f); } }
   fd = open64(path, O_RDONLY);
   if (fd >= 0 && fstat(fd, &s_open64) == 0) { ds_cmp_stat("  stat vs fstat(open64)", &s_stat, &s_open64); close(fd); }
#ifdef HAVE_STATX
   {
      struct statx sx;
      if (statx(AT_FDCWD, path, 0, STATX_BASIC_STATS, &sx) == 0) {
         printf("  stat vs statx: dev %s, ino %s, size %s\n",
                (makedev(sx.stx_dev_major, sx.stx_dev_minor) == s_stat.st_dev) ? "same" : "different",
                sx.stx_ino == s_stat.st_ino ? "same" : "different",
                (off_t) sx.stx_size == s_stat.st_size ? "same" : "different");
      }
   }
#endif
   ds_check_mapped("  maps", path);
   ds_errno("  access R_OK", access(path, R_OK) == 0 ? 0 : errno);
   ds_errno("  access X_OK", access(path, X_OK) == 0 ? 0 : errno);
   ds_errno("  faccessat R_OK", faccessat(AT_FDCWD, path, R_OK, 0) == 0 ? 0 : errno);
   ds_errno("  euidaccess R_OK", euidaccess(path, R_OK) == 0 ? 0 : errno);
   if (realpath(path, rp)) printf("  realpath same as path: %s%s\n", strcmp(rp, path) == 0 ? "yes" : "no",
                                  ds_is_cache_path(rp) ? "  <-- CACHE" : "");
   else ds_errno("  realpath", errno);
   cfn = canonicalize_file_name(path);
   if (cfn) { printf("  canonicalize_file_name same as realpath: %s%s\n", strcmp(cfn, rp) == 0 ? "yes" : "no",
                     ds_is_cache_path(cfn) ? "  <-- CACHE" : ""); free(cfn); }
   /* read first bytes via two routes and compare */
   {
      unsigned char a[256], c[256];
      ssize_t na = -1, nc = -1;
      fd = open(path, O_RDONLY); if (fd >= 0) { na = read(fd, a, sizeof a); close(fd); }
      fd = openat(AT_FDCWD, path, O_RDONLY); if (fd >= 0) { nc = read(fd, c, sizeof c); close(fd); }
      printf("  content open vs openat: %s\n", (na == nc && na > 0 && memcmp(a, c, na) == 0) ? "same" : "different");
   }
   /* st_mtime consistency (spindle copies lose mtime?) */
   r = stat(path, &s_stat);
   fd = open(path, O_RDONLY);
   if (r == 0 && fd >= 0 && fstat(fd, &s_fstat) == 0) {
      printf("  mtime stat vs fstat: %s\n", s_stat.st_mtime == s_fstat.st_mtime ? "same" : "different");
      printf("  uid/gid stat vs fstat: %s\n", (s_stat.st_uid == s_fstat.st_uid && s_stat.st_gid == s_fstat.st_gid) ? "same" : "different");
      close(fd);
   }
out:
   free(dup1); free(dup2);
}

int main(int argc, char **argv)
{
   struct link_map *m;
   void *h;
   ds_init(argc, argv);
   h = dlopen(ds_bpath("fileid/libfileid_a.so"), RTLD_NOW);
   if (!h) printf("dlopen a: %s\n", dlerror());
   h = dlopen(ds_bpath("fileid/libfileid_link.so"), RTLD_NOW);   /* symlink -> libfileid_b.so */
   if (!h) printf("dlopen link: %s\n", dlerror());
   check(ds_bpath("t_fileid"));                    /* the executable */
   check(ds_bpath("fileid/libfileid_link.so"));    /* through the symlink */
   for (m = _r_debug.r_map; m; m = m->l_next) {
      if (!m->l_name || !m->l_name[0]) continue;
      if (strstr(m->l_name, "libspindle")) continue;   /* spindle's own lib */
      check(m->l_name);
   }
   ds_leakscan("end");
   return 0;
}
