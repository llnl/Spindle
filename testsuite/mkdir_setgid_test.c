/* Regression test for spindle_mkdir()'s permission check.
 *
 * check_directory() requires a directory Spindle creates (or finds below the cachepath) to be ours
 * and closed to everyone else.  It compared the mode with exactly 0700, so a directory created
 * inside a setgid directory, which inherits the setgid bit and comes out as 02700, was rejected:
 * spindle exited 255 without a message.  The setgid bit is now the one bit tolerated.
 *
 * Checked here, calling the real spindle_mkdir.c:
 *   - creating a directory inside a setgid directory succeeds (this is the bug);
 *   - an existing 0700 and 02700 directory below the cachepath are accepted;
 *   - everything else is still rejected: any group or other permission bit, setuid, sticky, a
 *     directory owned by another group (only when this user has a second group to try).
 *
 * Exit status: 0 pass or skipped, 1 failure. */

#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* spindle_mkdir.c logs through Spindle's logging globals; define them here, with logging off, so
 * the file can be built into a stand-alone test. */
int spindle_debug_prints = 0;
char *spindle_debug_name = "mkdir_setgid_test";
FILE *spindle_debug_output_f = NULL;

int spindle_mkdir(const char *path);
int spindle_mkdir_in_cache(const char *path, const char *cachepath);

static int failures = 0;

static void check(const char *what, int ok)
{
   printf("%s - %s\n", ok ? "ok  " : "FAIL", what);
   if (!ok)
      failures++;
}

static void make(const char *path, mode_t mode)
{
   if (mkdir(path, 0700) < 0 || chmod(path, mode) < 0) {
      printf("FAIL - setup: cannot create %s with mode %o: %s\n", path, (unsigned) mode, strerror(errno));
      exit(1);
   }
}

/* Is a directory below the cachepath, with this mode, accepted?  The check runs on an existing
 * directory only when the path continues below it, hence the child component. */
static int accepted_with_mode(const char *cache, const char *name, mode_t mode)
{
   char dir[PATH_MAX], target[PATH_MAX];
   snprintf(dir, sizeof(dir), "%s/%s", cache, name);
   snprintf(target, sizeof(target), "%s/child", dir);
   make(dir, mode);
   return spindle_mkdir_in_cache(target, cache) == 0;
}

int main(void)
{
   const char *tmp = getenv("TMPDIR");
   char scratch[PATH_MAX], sg[PATH_MAX], path[PATH_MAX], cache[PATH_MAX];
   struct stat st;

   snprintf(scratch, sizeof(scratch), "%.200s/m.XXXXXX", tmp && *tmp ? tmp : "/tmp");
   if (!mkdtemp(scratch)) {
      printf("FAIL - mkdtemp: %s\n", strerror(errno));
      return 1;
   }
   chmod(scratch, 0700);   /* not setgid, whatever the parent was */

   /* A setgid parent.  Some filesystems ignore the bit; then there is nothing to test. */
   snprintf(sg, sizeof(sg), "%s/sg", scratch);
   make(sg, 02700);
   snprintf(path, sizeof(path), "%s/probe", sg);
   if (mkdir(path, 0700) < 0 || stat(path, &st) < 0 || !(st.st_mode & S_ISGID)) {
      printf("Skipping mkdir_setgid_test: a directory made in a setgid directory does not inherit the bit here\n");
      snprintf(path, sizeof(path), "rm -rf '%s'", scratch);
      return system(path) != 0;
   }
   rmdir(path);

   /* The bug: create a directory inside a setgid directory. */
   snprintf(path, sizeof(path), "%s/new", sg);
   check("directory created inside a setgid directory is accepted", spindle_mkdir(path) == 0);
   check("... and it exists with the setgid bit", stat(path, &st) == 0 && (st.st_mode & S_ISGID));

   /* Below a cachepath: existing directories are checked. */
   snprintf(cache, sizeof(cache), "%s/cache", scratch);
   make(cache, 0700);
   check("existing 0700 directory below the cachepath is accepted", accepted_with_mode(cache, "m0700", 0700));
   check("existing 02700 directory below the cachepath is accepted", accepted_with_mode(cache, "m2700", 02700));

   check("0770 (group access) is rejected", !accepted_with_mode(cache, "m0770", 0770));
   check("0750 (group read) is rejected", !accepted_with_mode(cache, "m0750", 0750));
   check("0701 (other execute) is rejected", !accepted_with_mode(cache, "m0701", 0701));
   check("0755 is rejected", !accepted_with_mode(cache, "m0755", 0755));
   check("0500 (not 0700) is rejected", !accepted_with_mode(cache, "m0500", 0500));
   check("02770 (setgid plus group access) is rejected", !accepted_with_mode(cache, "m2770", 02770));
   check("04700 (setuid) is rejected", !accepted_with_mode(cache, "m4700", 04700));
   check("01700 (sticky) is rejected", !accepted_with_mode(cache, "m1700", 01700));
   check("06700 (setuid and setgid) is rejected", !accepted_with_mode(cache, "m6700", 06700));

   /* A directory owned by another group is rejected, if this user has another group to use. */
   {
      gid_t groups[NGROUPS_MAX];
      int n = getgroups(NGROUPS_MAX, groups), i, tried = 0;
      char dir[PATH_MAX], target[PATH_MAX];
      snprintf(dir, sizeof(dir), "%s/othergrp", cache);
      snprintf(target, sizeof(target), "%s/child", dir);
      make(dir, 0700);
      for (i = 0; i < n && !tried; i++) {
         if (groups[i] == getegid())
            continue;
         if (chown(dir, (uid_t) -1, groups[i]) < 0)
            continue;   /* e.g. the group is not mappable in a sandbox: try the next one */
         tried = 1;
         check("a directory owned by another group is rejected", spindle_mkdir_in_cache(target, cache) == -1);
      }
      if (!tried)
         printf("skip - no second group this user can chown to; the other-group case was not checked\n");
   }

   snprintf(path, sizeof(path), "chmod -R u+rwx '%s'; rm -rf '%s'", scratch, scratch);
   if (system(path) != 0)
      printf("note: could not remove %s\n", scratch);

   if (failures) {
      printf("mkdir_setgid_test FAILED (%d)\n", failures);
      return 1;
   }
   printf("mkdir_setgid_test passed\n");
   return 0;
}
