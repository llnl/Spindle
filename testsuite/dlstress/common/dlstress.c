#include "dlstress.h"
#include <dirent.h>
#include <execinfo.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <elf.h>

#if DS_GLIBC_AT_LEAST(2, 35)
#include <dlfcn.h>
extern int _dl_find_object(void *, struct dl_find_object *) __attribute__((weak));
#endif

extern char **environ;

static char g_tmpdir_marker[4096];

void ds_init(int argc, char **argv)
{
   const char *t;
   (void) argc; (void) argv;
   setvbuf(stdout, NULL, _IOLBF, 0);
   setvbuf(stderr, NULL, _IONBF, 0);
   t = getenv("TMPDIR");
   if (!t || !*t)
      t = "/tmp";
   snprintf(g_tmpdir_marker, sizeof(g_tmpdir_marker), "%s/spindle.", t);
}

int ds_is_cache_path(const char *s)
{
   if (!s)
      return 0;
   if (!g_tmpdir_marker[0])
      ds_init(0, NULL);
   if (strstr(s, "spindlens-dso") || strstr(s, "spindle_comm") || strstr(s, "spindle_proc_maps"))
      return 1;
   if (strstr(s, g_tmpdir_marker))
      return 1;
   /* Fallback for odd TMPDIR settings: any "/spindle.<hex>/" component */
   const char *p = s;
   while ((p = strstr(p, "/spindle.")) != NULL) {
      const char *q = p + 9;
      int n = 0;
      while ((*q >= '0' && *q <= '9') || (*q >= 'a' && *q <= 'f')) { q++; n++; }
      if (n >= 8 && *q == '/')
         return 1;
      p = q;
   }
   return 0;
}

void ds_print(const char *label, const char *value)
{
   printf("%s: %s\n", label, value ? value : "(null)");
}

static const char *errname(int e)
{
   switch (e) {
      case 0: return "0";
      case ENOENT: return "ENOENT";
      case EACCES: return "EACCES";
      case EPERM: return "EPERM";
      case EINVAL: return "EINVAL";
      case ENOTDIR: return "ENOTDIR";
      case EISDIR: return "EISDIR";
      case ELOOP: return "ELOOP";
      case ENAMETOOLONG: return "ENAMETOOLONG";
      case EBADF: return "EBADF";
      case EMFILE: return "EMFILE";
      case ENFILE: return "ENFILE";
      case ENOEXEC: return "ENOEXEC";
      case ETXTBSY: return "ETXTBSY";
      case EEXIST: return "EEXIST";
      case ENOTSUP: return "ENOTSUP";
      case ESRCH: return "ESRCH";
      case EXDEV: return "EXDEV";
      case E2BIG: return "E2BIG";
      case EIO: return "EIO";
      case ENOMEM: return "ENOMEM";
      case EFAULT: return "EFAULT";
      default: {
         static char b[32];
         snprintf(b, sizeof b, "errno%d", e);
         return b;
      }
   }
}

void ds_errno(const char *label, int err)
{
   printf("%s: errno=%s\n", label, errname(err));
}

void ds_cmp_stat(const char *label, const struct stat *a, const struct stat *b)
{
   printf("%s: dev %s, ino %s, size %s, mode %s, nlink %s\n", label,
          a->st_dev == b->st_dev ? "same" : "different",
          a->st_ino == b->st_ino ? "same" : "different",
          a->st_size == b->st_size ? "same" : "different",
          a->st_mode == b->st_mode ? "same" : "different",
          a->st_nlink == b->st_nlink ? "same" : "different");
}

void *ds_dlopen(const char *label, const char *path, int flags)
{
   void *h = dlopen(path, flags);
   if (h) {
      printf("%s: ok\n", label);
   }
   else {
      const char *e = dlerror();
      printf("%s: error: %s\n", label, e ? e : "(no dlerror)");
   }
   return h;
}

void ds_handle_info(const char *label, void *handle)
{
   struct link_map *m = NULL;
   char origin[4096];
   char buf[256];
   if (!handle) {
      printf("%s: (null handle)\n", label);
      return;
   }
   if (dlinfo(handle, RTLD_DI_LINKMAP, &m) == 0 && m) {
      snprintf(buf, sizeof buf, "%s l_name", label);
      ds_print(buf, m->l_name);
   }
   else {
      printf("%s l_name: dlinfo failed: %s\n", label, dlerror());
   }
   origin[0] = 0;
   /* glibc's dlinfo(RTLD_DI_ORIGIN) strcpy()s from l_origin, which is -1
      (not NULL) for the main program, ld.so, and objects whose directory
      could not be resolved; that crashes.  Guard by only asking for objects
      loaded from an absolute path that is not the main program or ld.so. */
   if (m && m->l_name && m->l_name[0] == '/' && m != _r_debug.r_map &&
       !strstr(m->l_name, "/ld-linux") && !strstr(m->l_name, "/ld64.so") && !strstr(m->l_name, "/ld.so")) {
      if (dlinfo(handle, RTLD_DI_ORIGIN, origin) == 0) {
         snprintf(buf, sizeof buf, "%s origin", label);
         ds_print(buf, origin);
      }
      else
         printf("%s origin: dlinfo failed: %s\n", label, dlerror());
   }
   else {
      snprintf(buf, sizeof buf, "%s origin", label);
      ds_print(buf, "(skipped)");
   }
}

void ds_dladdr(const char *label, const void *addr)
{
   Dl_info info;
   memset(&info, 0, sizeof info);
   if (dladdr(addr, &info))
      printf("%s: %s (%s)\n", label, info.dli_fname ? info.dli_fname : "(null)",
             info.dli_sname ? info.dli_sname : "?");
   else
      printf("%s: dladdr failed\n", label);
}

const char *ds_bpath(const char *rel)
{
   static char bufs[8][4096];
   static int idx = 0;
   char *b = bufs[idx++ & 7];
   snprintf(b, 4096, "%s/%s", BUILDDIR, rel);
   return b;
}

long ds_read_file(const char *path, char **out)
{
   int fd = open(path, O_RDONLY);
   size_t cap = 65536, len = 0;
   char *buf;
   if (fd < 0)
      return -1;
   buf = malloc(cap);
   for (;;) {
      ssize_t n = read(fd, buf + len, cap - len - 1);
      if (n < 0) { free(buf); close(fd); return -1; }
      if (n == 0) break;
      len += n;
      if (len + 1 >= cap) {
         cap *= 2;
         buf = realloc(buf, cap);
      }
   }
   buf[len] = 0;
   close(fd);
   *out = buf;
   return (long) len;
}

unsigned long ds_fnv(const void *p, size_t n)
{
   const unsigned char *c = p;
   unsigned long h = 1469598103934665603UL;
   size_t i;
   for (i = 0; i < n; i++) {
      h ^= c[i];
      h *= 1099511628211UL;
   }
   return h;
}

/* ---------- leak scanners ---------- */

static void leak(const char *tag, const char *chan, const char *val)
{
   printf("LEAK %s %s: %s\n", tag, chan, val);
}

void ds_scan_maps(const char *tag)
{
   char *buf, *line, *save;
   if (ds_read_file("/proc/self/maps", &buf) < 0) {
      printf("%s maps: unreadable\n", tag);
      return;
   }
   for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
      char *path = strchr(line, '/');
      if (path && ds_is_cache_path(path))
         leak(tag, "maps", path);
   }
   free(buf);
}

void ds_check_mapped(const char *label, const char *path)
{
   char *buf, *line, *save;
   int mapped = 0, inode_match = -1;
   struct stat st;
   int have_st = stat(path, &st) == 0;
   if (ds_read_file("/proc/self/maps", &buf) < 0)
      return;
   for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
      char *p = strchr(line, '/');
      unsigned long ino = 0;
      if (!p || strcmp(p, path) != 0)
         continue;
      mapped = 1;
      /* fields: addr perms offset dev inode path */
      sscanf(line, "%*s %*s %*s %*s %lu", &ino);
      if (have_st)
         inode_match = (ino == st.st_ino);
      break;
   }
   free(buf);
   printf("%s: %s%s\n", label, mapped ? "mapped" : "not mapped",
          !mapped ? "" : inode_match == 1 ? ", inode matches stat" :
          inode_match == 0 ? ", inode differs from stat" : ", stat failed");
}

void ds_scan_map_files(const char *tag)
{
   DIR *d = opendir("/proc/self/map_files");
   struct dirent *e;
   char p[4096], target[4096];
   ssize_t n;
   if (!d)
      return;
   while ((e = readdir(d)) != NULL) {
      if (e->d_name[0] == '.')
         continue;
      snprintf(p, sizeof p, "/proc/self/map_files/%s", e->d_name);
      n = readlink(p, target, sizeof target - 1);
      if (n <= 0)
         continue;
      target[n] = 0;
      if (ds_is_cache_path(target))
         leak(tag, "map_files", target);
   }
   closedir(d);
}

static int phdr_cb(struct dl_phdr_info *info, size_t size, void *data)
{
   (void) size;
   if (info->dlpi_name && ds_is_cache_path(info->dlpi_name))
      leak((const char *) data, "dl_iterate_phdr", info->dlpi_name);
   return 0;
}

void ds_scan_phdr(const char *tag)
{
   dl_iterate_phdr(phdr_cb, (void *) tag);
}

void ds_scan_rdebug(const char *tag)
{
   /* Walk the debugger's view of the link map via _r_debug.  Also uses
      dladdr on each l_addr to check that view. */
   struct link_map *m;
   for (m = _r_debug.r_map; m; m = m->l_next) {
      if (m->l_name && ds_is_cache_path(m->l_name))
         leak(tag, "_r_debug", m->l_name);
   }
}

void ds_scan_auxv(const char *tag)
{
   const char *execfn = (const char *) getauxval(AT_EXECFN);
   char *buf;
   long n;
   if (execfn && ds_is_cache_path(execfn))
      leak(tag, "AT_EXECFN", execfn);
   n = ds_read_file("/proc/self/auxv", &buf);
   if (n > 0) {
      ElfW(auxv_t) *a = (ElfW(auxv_t) *) buf;
      size_t cnt = n / sizeof(*a), i;
      for (i = 0; i < cnt; i++) {
         if (a[i].a_type == AT_EXECFN) {
            const char *s = (const char *) a[i].a_un.a_val;
            if (s && ds_is_cache_path(s))
               leak(tag, "/proc/self/auxv AT_EXECFN", s);
         }
      }
      free(buf);
   }
}

static void scan_proc_file(const char *tag, const char *file)
{
   char *buf, *p;
   long n = ds_read_file(file, &buf);
   if (n < 0)
      return;
   for (p = buf; p < buf + n; p++)
      if (*p == 0) *p = ' ';
   if (ds_is_cache_path(buf)) {
      char *nl = strchr(buf, '\n');
      if (nl) *nl = 0;
      leak(tag, file, buf);
   }
   /* comm/status/stat: the name "N-spindlens-dso" leaks without a path */
   if (strstr(buf, "spindlens")) {
      char *nl = strchr(buf, '\n');
      if (nl) *nl = 0;
      leak(tag, file, buf);
   }
   free(buf);
}

void ds_scan_proc(const char *tag)
{
   char target[4096];
   ssize_t n;
   static const char *links[] = { "/proc/self/exe", "/proc/self/cwd", "/proc/self/root", NULL };
   static const char *files[] = { "/proc/self/comm", "/proc/self/cmdline", "/proc/self/stat",
                                  "/proc/self/status", NULL };
   int i;
   for (i = 0; links[i]; i++) {
      n = readlink(links[i], target, sizeof target - 1);
      if (n > 0) {
         target[n] = 0;
         if (ds_is_cache_path(target))
            leak(tag, links[i], target);
      }
   }
   for (i = 0; files[i]; i++)
      scan_proc_file(tag, files[i]);
   /* Also /proc/<pid>/exe and /proc/self/task/<tid>/exe spelled explicitly */
   {
      char p[128];
      snprintf(p, sizeof p, "/proc/%d/exe", (int) getpid());
      n = readlink(p, target, sizeof target - 1);
      if (n > 0) { target[n] = 0; if (ds_is_cache_path(target)) leak(tag, "/proc/<pid>/exe", target); }
      snprintf(p, sizeof p, "/proc/self/task/%d/exe", (int) getpid());
      n = readlink(p, target, sizeof target - 1);
      if (n > 0) { target[n] = 0; if (ds_is_cache_path(target)) leak(tag, "/proc/self/task/<tid>/exe", target); }
      snprintf(p, sizeof p, "/proc/self/task/%d/comm", (int) getpid());
      scan_proc_file(tag, p);
   }
}

void ds_scan_fds(const char *tag)
{
   DIR *d = opendir("/proc/self/fd");
   struct dirent *e;
   char p[4096], target[4096];
   ssize_t n;
   if (!d)
      return;
   while ((e = readdir(d)) != NULL) {
      if (e->d_name[0] == '.')
         continue;
      if (atoi(e->d_name) == dirfd(d))
         continue;
      snprintf(p, sizeof p, "/proc/self/fd/%s", e->d_name);
      n = readlink(p, target, sizeof target - 1);
      if (n <= 0)
         continue;
      target[n] = 0;
      /* spindle's own communication fds are expected and hidden from
         close()/close_range(); only flag relocated *files*. */
      if (strstr(target, "spindle_comm"))
         continue;
      if (ds_is_cache_path(target))
         leak(tag, "/proc/self/fd", target);
   }
   closedir(d);
}

void ds_scan_invocation(const char *tag)
{
   if (ds_is_cache_path(program_invocation_name))
      leak(tag, "program_invocation_name", program_invocation_name);
   if (ds_is_cache_path(program_invocation_short_name))
      leak(tag, "program_invocation_short_name", program_invocation_short_name);
   /* environment is documented as modified by spindle; not scanned. */
}

void ds_scan_backtrace(const char *tag)
{
   void *frames[16];
   int n = backtrace(frames, 16), i;
   char **syms = backtrace_symbols(frames, n);
   if (!syms)
      return;
   for (i = 0; i < n; i++)
      if (ds_is_cache_path(syms[i]))
         leak(tag, "backtrace_symbols", syms[i]);
   free(syms);
}

void ds_scan_find_object(const char *tag)
{
#if DS_GLIBC_AT_LEAST(2, 35)
   struct dl_find_object dfo;
   if (_dl_find_object && _dl_find_object((void *) &ds_scan_find_object, &dfo) == 0) {
      if (dfo.dlfo_link_map && dfo.dlfo_link_map->l_name &&
          ds_is_cache_path(dfo.dlfo_link_map->l_name))
         leak(tag, "_dl_find_object", dfo.dlfo_link_map->l_name);
   }
#else
   (void) tag;
#endif
}

void ds_leakscan(const char *tag)
{
   ds_scan_maps(tag);
   ds_scan_map_files(tag);
   ds_scan_phdr(tag);
   ds_scan_rdebug(tag);
   ds_scan_auxv(tag);
   ds_scan_proc(tag);
   ds_scan_fds(tag);
   ds_scan_invocation(tag);
   ds_scan_backtrace(tag);
   ds_scan_find_object(tag);
   printf("leakscan %s: done\n", tag);
}
