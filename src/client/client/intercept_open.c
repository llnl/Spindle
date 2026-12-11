/*
  This file is part of Spindle.  For copyright information see the COPYRIGHT 
  file in the top level directory, or at 
  https://github.com/hpc/Spindle/blob/master/COPYRIGHT

  This program is free software; you can redistribute it and/or modify it under
  the terms of the GNU Lesser General Public License (as published by the Free Software
  Foundation) version 2.1 dated February 1999.  This program is distributed in the
  hope that it will be useful, but WITHOUT ANY WARRANTY; without even the IMPLIED
  WARRANTY OF MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the terms 
  and conditions of the GNU Lesser General Public License for more details.  You should 
  have received a copy of the GNU Lesser General Public License along with this 
  program; if not, write to the Free Software Foundation, Inc., 59 Temple
  Place, Suite 330, Boston, MA 02111-1307 USA
*/

#define _GNU_SOURCE

#include <sys/types.h>
#include <sys/stat.h>
#include <string.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <stdarg.h>

#include "ldcs_api.h"
#include "client.h"
#include "client_heap.h"
#include "client_api.h"
#include "should_intercept.h"
#include "ccwarns.h"

#define INTERCEPT_OPEN
#if defined(INSTR_LIB)
#include "sym_alias.h"
#endif

int (*orig_open)(const char *pathname, int flags, ...);
int (*orig_open64)(const char *pathname, int flags, ...);
int (*orig_openat64)(int dirfd, const char *pathname, int flags, ...);
FILE* (*orig_fopen)(const char *pathname, const char *mode);
FILE* (*orig_fopen64)(const char *pathname, const char *mode);
int (*orig_close)(int fd);
int (*orig_close_range)(unsigned int first, unsigned int last, int flags);
void (*orig_closefrom)(int lowfd);
char* (*orig_dlerror)();
static int handle_proc_pid_maps_open(const char *path, char **newpath);

/* returns:
   0 if not existent
   -1 could not check, use orig open
   1 exists, newpath contains real location */
static int do_check_file(const char *path, char **newpath) {
   char *myname, *newname;
   int errcode;
  
   myname=(char *) path;
   debug_printf2("Open operation requesting file: %s\n", path);

   check_for_fork();
   if (ldcsid < 0 || !use_ldcs) {
      debug_printf3("no ldcs: open file query %s\n", myname);
      return -1;
   }
   sync_cwd();

   get_relocated_file(ldcsid, myname, 0, &newname, &errcode, NULL);

   if (newname != NULL) {
      *newpath=newname;
      debug_printf3("file found under path %s\n", *newpath);
      return 1;
   } else {
      *newpath=NULL;
      debug_printf3("file not found file, set errno to %d\n", errcode);
      errno = errcode ? errcode : ENOENT;
      return 0;
   }
}

//GCC correctly warns about undefined behavior when passing NULL to path.  But
// we're trying to keep the original program's undefined behavior, so we allow it.
GCC_DISABLE_WARNING("-Wnonnull");

static int call_orig_open(const char *path, int oflag, mode_t mode, int is_64)
{
   test_log(path);
   if (is_64) {
      if (orig_open64)
         return orig_open64(path, oflag, mode);
      else 
         return open64(path, oflag, mode);
   }
   else {
      if (orig_open) {
         return orig_open(path, oflag, mode);
      }
      else {
         return open(path, oflag, mode);
      }
   }
}

GCC_ENABLE_WARNING;

int open_worker(const char *path, int oflag, mode_t mode, int is_64)
{
   int rc;
   char *newpath;
   int result, exists;

   if (!path) {
      return call_orig_open(path, oflag, mode, is_64);
   }

   result = handle_proc_pid_maps_open(path, &newpath);
   if (result == 1) {
      rc = call_orig_open(newpath, oflag, mode, is_64);
      spindle_free(newpath);
      return rc;
   }
   
   result = open_filter(path, oflag);
   if (ldcsid < 0 || result == ORIG_CALL) {
      /* Use the original open */
      return call_orig_open(path, oflag, mode, is_64);
   }
   else if (result == REDIRECT) {
      /* Lookup and do open through local path */
      result = do_check_file(path, &newpath);
      if (result == 0) {
         /* File doesn't exist */
         set_errno(errno);
         return -1;
      }
      else if (result < 0) {
         /* Spindle error, fallback to orig open */
         return call_orig_open(path, oflag, mode, is_64);
      }
      else {
         /* Successfully redirect open */
         debug_printf("Redirecting 'open' call, %s to %s\n", path, newpath);
         rc = call_orig_open(newpath, oflag, mode, is_64);
         spindle_free(newpath);
         return rc;
      }
   }
   else if (result == EXCL_OPEN) {
      /* The file is being exclusively created.  Short-circuit error return
         if it exists */
      debug_printf("Testing for existance before exclusive open of %s\n", path);
      result = send_existance_test(ldcsid, (char *) path, &exists);
      if (result == -1 || !exists) {
         debug_printf3("File %s does not exist, allowing exclusive open\n", path);
         return call_orig_open(path, oflag, mode, is_64);
      }
      else {
         debug_printf3("File %s exists, faking EEXIST error return\n", path);
         set_errno(EEXIST);
         return -1;
      }
   }
   assert(0);
   return -1;
}

static FILE *call_orig_fopen(const char *path, const char *mode, int is_64)
{
   if (is_64) {
      if (orig_fopen64)
         return orig_fopen64(path, mode);
      else 
         return fopen(path, mode);
   }
   else {
      if (orig_fopen)
         return orig_fopen(path, mode);
      else 
         return fopen(path, mode);
   }
}

FILE *fopen_worker(const char *path, const char *mode, int is_64)
{
   FILE *rc;
   char *newpath;
   int result, exists;

   if (!path) {
      return call_orig_fopen(path, mode, is_64);      
   }
   result = handle_proc_pid_maps_open(path, &newpath);
   if (result == 1) {
      rc = call_orig_fopen(newpath, mode, is_64);
      spindle_free(newpath);
      return rc;
   }

   result = fopen_filter(path, mode);
   if (ldcsid < 0 || result == ORIG_CALL) {
      /* Use the original open */
      return call_orig_fopen(path, mode, is_64);
   }
   else if (result == REDIRECT) {
      /* Lookup and do open through local path */
      result = do_check_file(path, &newpath);
      if (result == 0) {
         /* File doesn't exist */
         set_errno(errno);
         return NULL;
      }
      else if (result < 0) {
         /* Spindle error, fallback to orig open */
         return call_orig_fopen(path, mode, is_64);
      }
      else {
         /* Successfully redirect open */
         debug_printf("Redirecting 'open' call, %s to %s\n", path, newpath);
         rc = call_orig_fopen(newpath, mode, is_64);
         spindle_free(newpath);
         return rc;
      }
   }
   else if (result == EXCL_OPEN) {
      /* The file is being exclusively created.  Short-circuit error return
         if it exists */
      debug_printf("Testing for existance before exclusive open of %s\n", path);
      result = get_existance_test(ldcsid, path, &exists);
      if (result == -1 || !exists) {
         debug_printf3("File %s does not exist, allowing exclusive open\n", path);
         return call_orig_fopen(path, mode, is_64);
      } 
      else {
         debug_printf3("File %s exists, faking EEXIST error return\n", path);
         set_errno(EEXIST);
         return NULL;
      }
   }
   assert(0);
   return NULL;
}

int rtcache_open(const char *path, int oflag, ...)
{
   va_list argp;
   mode_t mode = (mode_t) 0;

   va_start(argp, oflag);
   if (oflag & O_CREAT)
      mode = va_arg(argp, mode_t);
   va_end(argp);

   debug_printf3("potential open redirection of %s\n", path);

   return open_worker(path, oflag, mode, 0);
}

int rtcache_open64(const char *path, int oflag, ...)
{
   va_list argp;
   mode_t mode = (mode_t) 0;

   va_start(argp, oflag);
   if (oflag & O_CREAT)
      mode = va_arg(argp, mode_t);
   va_end(argp);

   debug_printf3("potential open64 redirection of %s\n", path);

   return open_worker(path, oflag, mode, 1);
}

static int is_absolute(const char *pathname)
{
   return (pathname && pathname[0] == '/');
}

int rtcache_openat64(int dirfd, const char *pathname, int oflag, ...)
{
   int result;
   va_list argp;
   mode_t mode = (mode_t) 0;

   va_start(argp, oflag);
   if (oflag & O_CREAT)
      mode = va_arg(argp, mode_t);
   va_end(argp);

   if (!is_absolute(pathname)) {
      if (orig_openat64) {
         return orig_openat64(dirfd, pathname, oflag, mode);
      }
      result = openat(dirfd, pathname, oflag, mode);
      if (result == -1) {
         set_errno(errno);
      }
      return result;
   }
   
   debug_printf3("potential openat64 redirection of %s\n", pathname);

   return open_worker(pathname, oflag, mode, 1);
}

FILE *rtcache_fopen(const char *path, const char *mode)
{
   debug_printf3("potential fopen redirection of %s\n", path);
   return fopen_worker(path, mode, 0);
}

FILE *rtcache_fopen64(const char *path, const char *mode)
{
   debug_printf3("potential fopen64 redirection of %s\n", path);
   return fopen_worker(path, mode, 1);
}

int rtcache_close(int fd)
{
   /* Don't let applications (looking at you, tcsh) close our FDs */
   check_for_fork();
   int result = fd_filter(fd);
   if (result == ERR_CALL) {
      set_errno(EBADF);
      return -1;
   }
   return orig_close(fd);
}

int rtcache_close_range(unsigned int first, unsigned int last, int flags)
{
   int fds[4];
   int n, i;
   unsigned int lowfd = first;

   check_for_fork();

   /* Make sure we call the original if we have
    * invalid arguments so we get EINVAL. */
   if (first > last)
      return orig_close_range(first, last, flags);

   /* Convert the close_range into a sequence of close_range calls, 
    * skipping over any of Spindle's own fds. */
   n = get_hidden_fds(fds);
   for (i = 0; i < n; i++) {
      unsigned int fd = (unsigned int) fds[i];
      if (fd < lowfd || fd > last)
         continue;
      if (fd > lowfd && orig_close_range(lowfd, fd - 1, flags) == -1)
         return -1;
      lowfd = fd + 1;
   }
   if (lowfd > last)
      return 0;
   return orig_close_range(lowfd, last, flags);
}

void rtcache_closefrom(int lowfd)
{
   /* glibc uses MAX(0, lowfd); mimic that behavior */
   if (rtcache_close_range(lowfd < 0 ? 0 : lowfd, ~0U, 0) == -1)
      orig_closefrom(lowfd);
}

char *dlerror_wrapper()
{
   char *message = NULL;
   if (orig_dlerror) 
      message = orig_dlerror();
   if (!message)
      return NULL;
   
   const char *prefix_str = "/__not_exists/";
   char *spindle_prefix = strstr(message, prefix_str);
   if (!spindle_prefix)
      return message;
   char *i = spindle_prefix;
   char *j = spindle_prefix + strlen(prefix_str);
   for (;;) {
      *i = *j;
      if (*j == '\0')
         break;
      i++;
      j++;
   }
   return message;
}

static int is_pid_maps(const char *s) {
   int i = 0;
   while (s[i] >= '0' && s[i] <= '9') i++;
   if (strcmp(s + i, "/maps") != 0)
      return -1;
   return atoi(s);
}

static int is_self_maps(const char *s) {
   if (strcmp(s, "self/maps") == 0)
      return getpid();
   return -1;
}

static int is_task_maps(const char *s) {
   const char *t = strstr(s, "/task/");
   if (!t)
      return -1;
   return is_pid_maps(t + 6);
}

static pid_t cached_pid = 0;
static char cached_path[4096];
static uint64_t cached_checksum = 0;

static int calc_proc_pid_maps_checksum(pid_t pid, uint64_t *checksum) {
   char buffer[128];
   int fd, result, i;
   snprintf(buffer, 128, "/proc/%d/maps", (int) pid);
   fd = open(buffer, O_RDONLY);
   if (fd == -1) {
      close(fd);
      return -1;
   }

   *checksum = 14695981039346656037ULL;
   for (;;) {
      result = read(fd, buffer, sizeof(buffer));
      if (result == 0)
         return 0;
      if (result == -1) {
         return -1;
      }
      for (i = 0; i < result; i++) {
         *checksum ^= (uint8_t)(buffer[i]);
         *checksum *= 1099511628211ULL;
      }
   }
}

static int handle_proc_pid_maps_open(const char *path, char **newpath)
{
   size_t len;
   pid_t pid = -1, result = -1;
   int query_result;
   const char *centerpart;
   char result_file[MAX_PATH_LEN+1];
   int chk_result = -1;
   uint64_t checksum = 0;

   if (strncmp("/proc/", path, 6) != 0)
      return 0;
   len = strlen(path);
   if (strcmp(path + len - 5, "/maps") != 0)
      return 0;   
   centerpart = path+6;
   if ((result = is_pid_maps(centerpart)) != -1) {
      // Matches pattern /proc/PID/maps"
      pid = result;
   }
   else if ((result = is_self_maps(centerpart)) != -1) {
      // Matches pattern /proc/self/maps"      
      pid = result;
   }
   else if ((result = is_task_maps(centerpart)) != -1) {
      // Matches pattern /proc/*/task/PID/maps"      
      pid = result;
   }
   else {
      debug_printf("Warning: Open /proc/*/maps file, of %s. But could not interpret pattern.\n", path);
      return 0;
   }

   chk_result = calc_proc_pid_maps_checksum(pid, &checksum);
   if (chk_result != -1 && pid == cached_pid && checksum == cached_checksum) {
      *newpath = spindle_strdup(cached_path);
      return 1;
   }

   debug_printf2("Requesting /proc/maps redirection of pid %d for file %s\n", pid, path);
   query_result = send_procmaps_query(ldcsid, pid, result_file);
   if (query_result == -1) {
      cached_pid = 0;
      cached_checksum = 0;
      debug_printf2("Problem while communicating with server. Not redirecting /proc/maps open of %s\n", path);
      return 0;
   }
   if (*result_file == '\0') {
      cached_pid = 0;
      cached_checksum = 0;
      debug_printf2("Server instructed us to self open /proc/maps file %s\n", path);
      return 0;
   }
   if (chk_result != -1) {
      cached_pid = pid;
      cached_checksum = checksum;
      strncpy(cached_path, result_file, sizeof(cached_path));
   }
   *newpath = spindle_strdup(result_file);
   debug_printf2("Redirected /proc/maps of pid %d for file %s to file %s\n", pid, path, *newpath);
   return 1;
}
