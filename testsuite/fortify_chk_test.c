#define _GNU_SOURCE
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The compiler only uses __readlink_chk, __readlinkat_chk and __realpath_chk when fortification
 * is enabled and the level is > 0. */
#if !defined(__USE_FORTIFY_LEVEL) || __USE_FORTIFY_LEVEL == 0
#error "fortify_chk_test must be built with optimization and _FORTIFY_SOURCE"
#endif

#define TARGET "libtest10.so"

/* The compiler only actually inserts calls to the _chk functions when it
 * can't prove statically that the size is safe. This is volatile to defeat this check
 * to force the compiler to use the checked versions. */
static volatile size_t link_len = PATH_MAX;

/* Checks that __readlink_chk, __readlinkat_chk and __realpath_chk are intercepted by Spindle by
 * verifying that the paths are to the original rather than in Spindle's cache.
 * This has to be a separate test rather than part of the main test_driver because
 * test_driver is compiled with -O0, which disables fortification.*/
int main(void)
{
   char expected[PATH_MAX], fdpath[64], linkbuf[PATH_MAX], resolved[PATH_MAX];
   ssize_t len;
   int fd, dirfd, result = 0;

   if (!getcwd(expected, sizeof(expected))) {
      perror("getcwd");
      return 1;
   }
   strncat(expected, "/" TARGET, sizeof(expected) - strlen(expected) - 1);

   /* Open a file... */
   fd = open(TARGET, O_RDONLY);
   if (fd == -1) {
      perror("open " TARGET);
      return 1;
   }

   /* then read the link corresponding to the opened fd from /proc/self/fd... */
   snprintf(fdpath, sizeof(fdpath), "/proc/self/fd/%d", fd);
   memset(linkbuf, 0, sizeof(linkbuf));
   len = readlink(fdpath, linkbuf, link_len);
   if (len == -1 || strcmp(linkbuf, expected) != 0) {
      fprintf(stderr, " readlink(%s) returned '%s', expected '%s'\n", fdpath, linkbuf, expected);
      result = 1;
   }

   /* then read the same link relative to a directory fd for /proc/self/fd... */
   dirfd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY);
   if (dirfd == -1) {
      perror("open /proc/self/fd");
      return 1;
   }
   memset(linkbuf, 0, sizeof(linkbuf));
   len = readlinkat(dirfd, fdpath + strlen("/proc/self/fd/"), linkbuf, link_len);
   if (len == -1 || strcmp(linkbuf, expected) != 0) {
      fprintf(stderr, " readlinkat(%s) returned '%s', expected '%s'\n", fdpath, linkbuf, expected);
      result = 1;
   }
   close(dirfd);

   /* and check that realpath is the original path, not the relocated one. */
   memset(resolved, 0, sizeof(resolved));
   if (!realpath(fdpath, resolved) || strcmp(resolved, expected) != 0) {
      fprintf(stderr, " realpath(%s) returned '%s', expected '%s'\n", fdpath, resolved, expected);
      result = 1;
   }

   close(fd);
   printf(result ? "FAILED.\n" : "PASSED.\n");
   return result;
}
