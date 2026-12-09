/*
 * Spindle ships its own realpath() (copied from glibc and modified) and
 * intercepts readlink/readlinkat.  Edge cases, all evaluated on paths that
 * involve relocated libraries so the interception fires:
 *
 *   - 40-deep symlink chain (ELOOP at 40 in glibc)
 *   - symlink loop
 *   - ".." past "/" and through symlinks (physical resolution)
 *   - trailing slash on a file (ENOTDIR), on a symlink-to-file
 *   - path exactly PATH_MAX-1 and PATH_MAX+ characters
 *   - realpath(p, NULL) and realpath(p, buf) both
 *   - relative path with cwd a symlink
 *   - /proc/self/cwd/lib and /proc/self/fd/N/.. forms
 *   - readlink with buffer smaller than the result (truncation, no NUL)
 *   - readlink on a symlink that points into the cache? (we can't create
 *     one natively... but we CAN create a symlink whose target text contains
 *     "spindle." to make sure spindle doesn't "fix" legitimate targets)
 *   - readlink on a symlink whose target is a relative path
 *   - readlink(bufsiz=0) -> EINVAL
 *   - readlinkat with dirfd and relative, with AT_FDCWD, with empty path
 *     and an O_PATH|O_NOFOLLOW fd (AT_EMPTY_PATH style: readlinkat(fd, ""))
 */
#include "dlstress.h"
#include <limits.h>

static void rp(const char *label, const char *path)
{
   char buf[PATH_MAX];
   char *r = realpath(path, buf);
   if (r) printf("%s: %s%s\n", label, strcmp(r, BUILDDIR) == 0 ? "BUILDDIR" :
                 strncmp(r, BUILDDIR "/", strlen(BUILDDIR) + 1) == 0 ? r + strlen(BUILDDIR) + 1 : r,
                 ds_is_cache_path(r) ? "   <-- CACHE" : "");
   else ds_errno(label, errno);
   r = realpath(path, NULL);
   if (r) { printf("%s (alloc): %s\n", label, strcmp(r, buf) == 0 ? "same" : "DIFFERENT"); free(r); }
   else { char l[256]; snprintf(l, sizeof l, "%s (alloc)", label); ds_errno(l, errno); }
}

static void rl(const char *label, const char *path, size_t bufsz)
{
   char buf[PATH_MAX];
   ssize_t n;
   memset(buf, 'X', sizeof buf);
   n = readlink(path, buf, bufsz);
   if (n < 0) { ds_errno(label, errno); return; }
   printf("%s: len=%ld nul-terminated=%s", label, (long) n, (n < (ssize_t) bufsz && buf[n] == 0) ? "yes" : "no");
   printf(" value=%.*s%s\n", (int) n, buf, (n < (ssize_t) sizeof buf && buf[n] == 'X') ? " (untouched after)" : "");
}

int main(int argc, char **argv)
{
   char big[PATH_MAX + 100];
   ds_init(argc, argv);
   chdir(BUILDDIR);
   /* make sure the libs are actually loaded so spindle has relocated them */
   dlopen(ds_bpath("realpath/libreal.so"), RTLD_NOW);

   rp("plain", "realpath/libreal.so");
   rp("chain39 (ok)", "realpath/chain39.so");
   rp("chain40 (ELOOP?)", "realpath/chain40.so");
   rp("chain41 (ELOOP)", "realpath/chain41.so");
   rp("loop", "realpath/loop_a.so");
   rp("dotdot past root", "/../../../../" BUILDDIR "/realpath/libreal.so");
   rp("dotdot through dir symlink", "realpath/dirlink/../libreal.so");
   rp("trailing slash on file", "realpath/libreal.so/");
   rp("trailing slash on symlink to file", "realpath/chain39.so/");
   rp("dot slash", "./realpath/./libreal.so");
   rp("double slash", "realpath//libreal.so");
   rp("/proc/self/cwd", "/proc/self/cwd/realpath/libreal.so");
   {
      int fd = open("realpath", O_RDONLY | O_DIRECTORY);
      snprintf(big, sizeof big, "/proc/self/fd/%d/libreal.so", fd);
      rp("/proc/self/fd/N/libreal.so", big);
      snprintf(big, sizeof big, "/proc/self/fd/%d/../realpath/libreal.so", fd);
      rp("/proc/self/fd/N/../realpath/libreal.so", big);
      close(fd);
   }
   rp("nonexistent last component", "realpath/nope.so");
   rp("nonexistent middle component", "realpath/nope/libreal.so");
   rp("symlink to relative target", "realpath/rel_link.so");
   rp("symlink with 'spindle.' in target text", "realpath/spindlelike.so");
   rp("symlink to absolute target in other dir", "realpath/abs_link.so");
   {
      /* exactly PATH_MAX - 1 chars: pad with /./././ */
      size_t base = strlen(BUILDDIR "/realpath/libreal.so");
      size_t need = PATH_MAX - 1 - base;
      char *p = big;
      p += sprintf(p, "%s/realpath", BUILDDIR);
      while (need >= 2) { *p++ = '/'; *p++ = '.'; need -= 2; }
      sprintf(p, "/libreal.so");
      printf("long path len=%zu\n", strlen(big));
      rp("PATH_MAX-1 path", big);
      /* and over */
      memmove(big + 2, big, strlen(big) + 1); big[0] = '/'; big[1] = '.';
      p = big + strlen(big);
      for (int i = 0; i < 50; i++) { *p++ = '/'; *p++ = '.'; } *p = 0;
      printf("long path len=%zu\n", strlen(big));
      rp("over PATH_MAX path", big);
   }
   /* cwd is a symlink */
   chdir(ds_bpath("realpath/dirlink"));
   rp("relative from symlinked cwd", "libreal.so");
   rp("dotdot from symlinked cwd", "../realpath/libreal.so");
   chdir(BUILDDIR);

   printf("-- readlink\n");
   rl("readlink chain39", "realpath/chain39.so", PATH_MAX);
   rl("readlink small buffer (4)", "realpath/chain39.so", 4);
   rl("readlink bufsiz 0", "realpath/chain39.so", 0);
   rl("readlink exact size", "realpath/rel_link.so", strlen("libreal.so"));
   rl("readlink regular file", "realpath/libreal.so", PATH_MAX);
   rl("readlink spindlelike", "realpath/spindlelike.so", PATH_MAX);
   rl("readlink rel target", "realpath/rel_link.so", PATH_MAX);
   rl("readlink abs target", "realpath/abs_link.so", PATH_MAX);
   rl("readlink dir symlink", "realpath/dirlink", PATH_MAX);
   rl("readlink dangling", "realpath/dangling.so", PATH_MAX);
   rl("readlink nonexistent", "realpath/nope.so", PATH_MAX);
   rl("readlink through file", "realpath/libreal.so/x", PATH_MAX);
   {
      char buf[PATH_MAX]; ssize_t n;
      int dfd = open("realpath", O_RDONLY | O_DIRECTORY);
      n = readlinkat(dfd, "chain39.so", buf, sizeof buf - 1);
      if (n > 0) { buf[n] = 0; ds_print("readlinkat dirfd", buf); } else ds_errno("readlinkat dirfd", errno);
      n = readlinkat(AT_FDCWD, "realpath/chain39.so", buf, sizeof buf - 1);
      if (n > 0) { buf[n] = 0; ds_print("readlinkat AT_FDCWD", buf); } else ds_errno("readlinkat AT_FDCWD", errno);
      n = readlinkat(dfd, BUILDDIR "/realpath/chain39.so", buf, sizeof buf - 1);
      if (n > 0) { buf[n] = 0; ds_print("readlinkat dirfd+abs", buf); } else ds_errno("readlinkat dirfd+abs", errno);
      int lfd = open("realpath/chain39.so", O_PATH | O_NOFOLLOW);
      n = readlinkat(lfd, "", buf, sizeof buf - 1);
      if (n > 0) { buf[n] = 0; ds_print("readlinkat(O_PATH|NOFOLLOW fd, \"\")", buf); } else ds_errno("readlinkat(fd, \"\")", errno);
      close(lfd); close(dfd);
      /* readlink of /proc/self/fd/N where N is the lib opened via symlink */
      int ffd = open("realpath/chain39.so", O_RDONLY);
      char pp[64]; snprintf(pp, sizeof pp, "/proc/self/fd/%d", ffd);
      rl("readlink /proc/self/fd (opened via symlink)", pp, PATH_MAX);
      close(ffd);
   }
   ds_leakscan("end");
   return 0;
}
