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

/**
 * Emulates the opendir/readdir family for directories under the python
 * prefixes.  opendir asks the server for an encoded listing of the directory
 * (see dirlist.h), and the returned DIR* is a spindle_dir_t that the other
 * functions read from.  DIR*s that spindle didn't create are passed to libc.
 **/

#if !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include <string.h>
#include <stddef.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>

#include "ldcs_api.h"
#include "client.h"
#include "client_heap.h"
#include "client_api.h"
#include "should_intercept.h"
#include "intercept.h"
#include "dirlist.h"
#include "ccwarns.h"

DIR *(*orig_opendir)(const char *name);
int (*orig_closedir)(DIR *dirp);
struct dirent *(*orig_readdir)(DIR *dirp);
struct dirent64 *(*orig_readdir64)(DIR *dirp);
int (*orig_readdir_r)(DIR *dirp, struct dirent *entry, struct dirent **result);
int (*orig_readdir64_r)(DIR *dirp, struct dirent64 *entry, struct dirent64 **result);
int (*orig_dirfd)(DIR *dirp);
void (*orig_rewinddir)(DIR *dirp);
long (*orig_telldir)(DIR *dirp);
void (*orig_seekdir)(DIR *dirp, long loc);

typedef struct {
   char *path;                /* Path the application passed to opendir */
   unsigned char *buffer;     /* Encoded listing read from the cache */
   dirlist_entry_t *entries;
   char *names;
   unsigned long num_entries;
   unsigned long cur;
   int fd;                    /* Real directory fd, opened on first dirfd() call */
   struct dirent ent;
   struct dirent64 ent64;
} spindle_dir_t;

/* All live spindle_dir_t's.  Protected by dir_lock, which is taken before (never after) heap_lock. */
static struct lock_t dir_lock;
static spindle_dir_t **open_dirs;
static volatile unsigned long open_dirs_count;
static unsigned long open_dirs_size;

void reset_dir_lock()
{
   reset_lock(&dir_lock);
}

static int register_dir(spindle_dir_t *d)
{
   spindle_dir_t **newdirs;

   if (lock(&dir_lock) == -1)
      return -1;
   if (open_dirs_count == open_dirs_size) {
      open_dirs_size = open_dirs_size ? open_dirs_size * 2 : 16;
      newdirs = (spindle_dir_t **) spindle_realloc(open_dirs, open_dirs_size * sizeof(*open_dirs));
      if (!newdirs) {
         unlock(&dir_lock);
         return -1;
      }
      open_dirs = newdirs;
   }
   open_dirs[open_dirs_count++] = d;
   unlock(&dir_lock);
   return 0;
}

/**
 * If dirp is one of ours, return it with dir_lock held.  Otherwise return NULL
 * without the lock.
 **/
static spindle_dir_t *lock_and_find(DIR *dirp)
{
   unsigned long i;

   if (!dirp)
      return NULL;
   check_for_fork();
   /* A DIR* is registered before opendir returns it, so if nothing is
      registered then dirp can't be ours.  Skips the lock for libc streams. */
   if (open_dirs_count == 0)
      return NULL;
   if (lock(&dir_lock) == -1)
      return NULL;
   for (i = 0; i < open_dirs_count; i++) {
      if (open_dirs[i] == (spindle_dir_t *) dirp)
         return open_dirs[i];
   }
   unlock(&dir_lock);
   return NULL;
}

/* Must hold dir_lock */
static void unregister_dir(spindle_dir_t *d)
{
   unsigned long i;
   for (i = 0; i < open_dirs_count; i++) {
      if (open_dirs[i] == d) {
         open_dirs[i] = open_dirs[--open_dirs_count];
         return;
      }
   }
}

static void free_dir(spindle_dir_t *d)
{
   if (d->path)
      spindle_free(d->path);
   if (d->buffer)
      spindle_free(d->buffer);
   spindle_free(d);
}

/**
 * Read and validate an encoded listing from the cache.  Returns -1 on a spindle error.
 **/
static int read_dirlist(const char *localpath, unsigned char **buffer_out, size_t *size_out)
{
   int fd, result;
   struct stat st;
   unsigned char *buffer = NULL;
   size_t size, pos = 0;
   ssize_t rc;

   fd = open(localpath, O_RDONLY | O_CLOEXEC);
   if (fd == -1) {
      err_printf("Failed to open dirlist file %s: %s\n", localpath, strerror(errno));
      return -1;
   }
   result = fstat(fd, &st);
   if (result == -1) {
      err_printf("Failed to stat dirlist file %s: %s\n", localpath, strerror(errno));
      goto error;
   }
   size = (size_t) st.st_size;
   buffer = (unsigned char *) spindle_malloc(size ? size : 1);
   if (!buffer)
      goto error;
   while (pos < size) {
      rc = read(fd, buffer + pos, size - pos);
      if (rc == -1 && (errno == EINTR || errno == EAGAIN))
         continue;
      if (rc <= 0) {
         err_printf("Failed to read dirlist file %s\n", localpath);
         goto error;
      }
      pos += rc;
   }
   close(fd);
   *buffer_out = buffer;
   *size_out = size;
   return 0;

  error:
   if (buffer)
      spindle_free(buffer);
   close(fd);
   return -1;
}

static int parse_dirlist(spindle_dir_t *d, size_t size, int *errcode)
{
   dirlist_header_t header;
   unsigned long i;
   dirlist_entry_t *e;

   if (size < sizeof(header))
      return -1;
   memcpy(&header, d->buffer, sizeof(header));
   if (header.magic != DIRLIST_MAGIC || header.version != DIRLIST_VERSION)
      return -1;
   if (sizeof(header) + (size_t) header.num_entries * sizeof(dirlist_entry_t) + header.names_size != size)
      return -1;

   *errcode = header.errcode;
   d->num_entries = header.num_entries;
   d->entries = (dirlist_entry_t *) (d->buffer + sizeof(header));
   d->names = (char *) (d->entries + header.num_entries);

   for (i = 0; i < d->num_entries; i++) {
      e = d->entries + i;
      if (e->name_len >= sizeof(d->ent.d_name) ||
          e->name_offset + e->name_len >= header.names_size ||
          d->names[e->name_offset + e->name_len] != '\0')
         return -1;
   }
   return 0;
}

/**
 * Returns ORIG_CALL if the original opendir should be run, otherwise the result
 * (or NULL with errno set) in *result.
 **/
static int handle_opendir(const char *name, DIR **result)
{
   char *localpath = NULL;
   spindle_dir_t *d = NULL;
   unsigned char *buffer = NULL;
   size_t size;
   int rc, errcode = 0;

   check_for_fork();
   if (ldcsid < 0 || !use_ldcs || !name)
      return ORIG_CALL;
   sync_cwd();

   if (dir_filter(name) == ORIG_CALL) {
      debug_printf3("Allowing original opendir on %s\n", name);
      return ORIG_CALL;
   }

   rc = get_dirlist_result(ldcsid, name, &localpath);
   if (rc == STAT_SELF_OPEN || rc == -1) {
      debug_printf3("Spindle has no listing for %s. Allowing original opendir\n", name);
      return ORIG_CALL;
   }
   test_log(localpath);

   rc = read_dirlist(localpath, &buffer, &size);
   if (rc == -1) {
      err_printf("Could not read listing of %s from %s. Allowing original opendir\n", name, localpath);
      spindle_free(localpath);
      return ORIG_CALL;
   }

   d = (spindle_dir_t *) spindle_malloc(sizeof(*d));
   if (!d)
      goto spindle_error;
   memset(d, 0, sizeof(*d));
   d->fd = -1;
   d->buffer = buffer;
   buffer = NULL;
   if (parse_dirlist(d, size, &errcode) == -1) {
      err_printf("Malformed directory listing for %s in %s\n", name, localpath);
      goto spindle_error;
   }

   if (errcode) {
      debug_printf2("Spindle reports opendir(%s) fails with %s\n", name, strerror(errcode));
      free_dir(d);
      spindle_free(localpath);
      set_errno(errcode);
      *result = NULL;
      return REDIRECT;
   }

   d->path = spindle_strdup(name);
   if (!d->path || register_dir(d) == -1)
      goto spindle_error;

   debug_printf2("Redirected opendir(%s) to listing at %s with %lu entries\n", name, localpath, d->num_entries);
   spindle_free(localpath);
   *result = (DIR *) d;
   return REDIRECT;

  spindle_error:
   if (buffer)
      spindle_free(buffer);
   if (d)
      free_dir(d);
   spindle_free(localpath);
   return ORIG_CALL;
}

#define DIRENT_RECLEN(TYPE, NAMELEN) \
   ((offsetof(TYPE, d_name) + (NAMELEN) + 1 + 7) & ~((size_t) 7))

/* Must hold dir_lock. Returns NULL at end of directory. */
static dirlist_entry_t *next_entry(spindle_dir_t *d)
{
   if (d->cur >= d->num_entries)
      return NULL;
   return d->entries + d->cur++;
}

static void fill_dirent(spindle_dir_t *d, dirlist_entry_t *e, struct dirent *ent)
{
   ent->d_ino = (ino_t) e->d_ino;
   ent->d_off = (off_t) d->cur;
   ent->d_reclen = DIRENT_RECLEN(struct dirent, e->name_len);
   ent->d_type = e->d_type;
   memcpy(ent->d_name, d->names + e->name_offset, e->name_len + 1);
}

static void fill_dirent64(spindle_dir_t *d, dirlist_entry_t *e, struct dirent64 *ent)
{
   ent->d_ino = (ino64_t) e->d_ino;
   ent->d_off = (off64_t) d->cur;
   ent->d_reclen = DIRENT_RECLEN(struct dirent64, e->name_len);
   ent->d_type = e->d_type;
   memcpy(ent->d_name, d->names + e->name_offset, e->name_len + 1);
}

DIR *rtcache_opendir(const char *name)
{
   DIR *result;
   if (handle_opendir(name, &result) == REDIRECT)
      return result;
   if (orig_opendir)
      return orig_opendir(name);
   result = opendir(name);
   if (!result)
      set_errno(errno);
   return result;
}

int rtcache_closedir(DIR *dirp)
{
   spindle_dir_t *d;
   int result = 0, error = 0;

   d = lock_and_find(dirp);
   if (!d) {
      if (orig_closedir)
         return orig_closedir(dirp);
      result = closedir(dirp);
      if (result == -1)
         set_errno(errno);
      return result;
   }
   unregister_dir(d);
   unlock(&dir_lock);

   if (d->fd != -1) {
      result = close(d->fd);
      error = errno;
   }
   free_dir(d);
   if (result == -1)
      set_errno(error);
   return result;
}

struct dirent *rtcache_readdir(DIR *dirp)
{
   spindle_dir_t *d;
   dirlist_entry_t *e;
   struct dirent *result = NULL;

   d = lock_and_find(dirp);
   if (!d) {
      if (orig_readdir)
         return orig_readdir(dirp);
      errno = 0;
      result = readdir(dirp);
      if (errno)
         set_errno(errno);
      return result;
   }
   e = next_entry(d);
   if (e) {
      fill_dirent(d, e, &d->ent);
      result = &d->ent;
   }
   unlock(&dir_lock);
   return result;
}

struct dirent64 *rtcache_readdir64(DIR *dirp)
{
   spindle_dir_t *d;
   dirlist_entry_t *e;
   struct dirent64 *result = NULL;

   d = lock_and_find(dirp);
   if (!d) {
      if (orig_readdir64)
         return orig_readdir64(dirp);
      errno = 0;
      result = readdir64(dirp);
      if (errno)
         set_errno(errno);
      return result;
   }
   e = next_entry(d);
   if (e) {
      fill_dirent64(d, e, &d->ent64);
      result = &d->ent64;
   }
   unlock(&dir_lock);
   return result;
}

GCC_DISABLE_WARNING("-Wdeprecated-declarations")
int rtcache_readdir_r(DIR *dirp, struct dirent *entry, struct dirent **result)
{
   spindle_dir_t *d;
   dirlist_entry_t *e;

   d = lock_and_find(dirp);
   if (!d) {
      return orig_readdir_r ? orig_readdir_r(dirp, entry, result) : readdir_r(dirp, entry, result);
   }
   e = next_entry(d);
   if (e) {
      fill_dirent(d, e, entry);
      *result = entry;
   }
   else
      *result = NULL;
   unlock(&dir_lock);
   return 0;
}

int rtcache_readdir64_r(DIR *dirp, struct dirent64 *entry, struct dirent64 **result)
{
   spindle_dir_t *d;
   dirlist_entry_t *e;

   d = lock_and_find(dirp);
   if (!d)
      return orig_readdir64_r ? orig_readdir64_r(dirp, entry, result) : readdir64_r(dirp, entry, result);
   e = next_entry(d);
   if (e) {
      fill_dirent64(d, e, entry);
      *result = entry;
   }
   else
      *result = NULL;
   unlock(&dir_lock);
   return 0;
}
GCC_ENABLE_WARNING;

int rtcache_dirfd(DIR *dirp)
{
   spindle_dir_t *d;
   int fd, error, result;

   d = lock_and_find(dirp);
   if (!d) {
      if (orig_dirfd)
         return orig_dirfd(dirp);
      result = dirfd(dirp);
      if (result == -1)
         set_errno(errno);
      return result;
   }
   if (d->fd == -1) {
      d->fd = open(d->path, O_RDONLY | O_NONBLOCK | O_DIRECTORY | O_CLOEXEC);
      if (d->fd == -1) {
         error = errno;
         debug_printf("WARNING: Could not open real directory %s for dirfd: %s\n", d->path, strerror(error));
         unlock(&dir_lock);
         set_errno(error);
         return -1;
      }
      debug_printf3("Opened real directory %s as fd %d for dirfd\n", d->path, d->fd);
   }
   fd = d->fd;
   unlock(&dir_lock);
   return fd;
}

void rtcache_rewinddir(DIR *dirp)
{
   spindle_dir_t *d;

   d = lock_and_find(dirp);
   if (!d) {
      if (orig_rewinddir)
         orig_rewinddir(dirp);
      else
         rewinddir(dirp);
      return;
   }
   d->cur = 0;
   unlock(&dir_lock);
}

long rtcache_telldir(DIR *dirp)
{
   spindle_dir_t *d;
   long result;

   d = lock_and_find(dirp);
   if (!d)
      return orig_telldir ? orig_telldir(dirp) : telldir(dirp);
   result = (long) d->cur;
   unlock(&dir_lock);
   return result;
}

void rtcache_seekdir(DIR *dirp, long loc)
{
   spindle_dir_t *d;

   d = lock_and_find(dirp);
   if (!d) {
      if (orig_seekdir)
         orig_seekdir(dirp, loc);
      else
         seekdir(dirp, loc);
      return;
   }
   if (loc < 0)
      d->cur = 0;
   else if ((unsigned long) loc > d->num_entries)
      d->cur = d->num_entries;
   else
      d->cur = (unsigned long) loc;
   unlock(&dir_lock);
}
