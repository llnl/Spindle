/*
 * Object identity: glibc dedups loaded objects by (st_dev, st_ino) and by
 * SONAME.  Spindle's cache can key objects differently (by path, by realpath,
 * by content), so this test checks that:
 *
 *   - two hard links to one library (no SONAME) opened by both names yield
 *     ONE handle and ONE constructor run;
 *   - two byte-identical copies at different paths yield TWO objects;
 *   - a path and its "dir/../dir/" equivalent dedup to one;
 *   - a symlink chain (3 deep) and the target dedup to one;
 *   - a copy with the same SONAME as an already loaded lib dedups to the
 *     loaded one even though the path/inode differ;
 *   - st_ino/st_dev from stat() match what /proc/self/maps shows for the
 *     mapped file, and fstat() of an fd open on the path agrees with stat();
 *   - stat() of a hard-link name reports st_nlink == 2 both times.
 */
#include "dlstress.h"

static void *op(const char *label, const char *rel)
{
   void *h = ds_dlopen(label, ds_bpath(rel), RTLD_NOW);
   return h;
}

static void stats(const char *label, const char *rel)
{
   struct stat a, b;
   const char *p = ds_bpath(rel);
   int fd = open(p, O_RDONLY);
   if (stat(p, &a) != 0) { ds_errno(label, errno); return; }
   if (fd < 0 || fstat(fd, &b) != 0) { printf("%s: open/fstat failed\n", label); return; }
   ds_cmp_stat(label, &a, &b);
   printf("%s nlink: %d\n", label, (int) a.st_nlink);
   close(fd);
}

int main(int argc, char **argv)
{
   void *h1, *h2, *h3, *h4, *h5, *h6, *h7, *h8;
   ds_init(argc, argv);

   printf("-- hard links\n");
   stats("link1 stat", "identity/libhl1.so");
   h1 = op("open libhl1.so", "identity/libhl1.so");
   h2 = op("open libhl2.so (hard link)", "identity/libhl2.so");
   printf("hard links same handle: %s\n", h1 == h2 ? "yes" : "no");
   if (h1) ds_handle_info("hl1", h1);
   if (h2) ds_handle_info("hl2", h2);
   ds_check_mapped("hl1 in maps", ds_bpath("identity/libhl1.so"));
   ds_check_mapped("hl2 in maps", ds_bpath("identity/libhl2.so"));
   stats("link2 stat after load", "identity/libhl2.so");

   printf("-- identical copies\n");
   h3 = op("open libcopy1.so", "identity/libcopy1.so");
   h4 = op("open libcopy2.so (byte-identical copy)", "identity/libcopy2.so");
   printf("copies same handle: %s\n", h3 == h4 ? "yes" : "no");

   printf("-- dir/../dir path\n");
   h5 = op("open identity/../identity/libcopy1.so", "identity/../identity/libcopy1.so");
   printf("dotdot same as copy1: %s\n", h5 == h3 ? "yes" : "no");
   if (h5) ds_handle_info("dotdot", h5);

   printf("-- symlink chain\n");
   h6 = op("open libchain3.so -> chain2 -> chain1 -> libcopy2.so", "identity/libchain3.so");
   printf("chain same as copy2: %s\n", h6 == h4 ? "yes" : "no");
   if (h6) ds_handle_info("chain", h6);
   stats("chain3 stat", "identity/libchain3.so");
   {
      struct stat l;
      if (lstat(ds_bpath("identity/libchain3.so"), &l) == 0)
         printf("chain3 lstat is symlink: %s\n", S_ISLNK(l.st_mode) ? "yes" : "no");
      char buf[4096];
      ssize_t n = readlink(ds_bpath("identity/libchain3.so"), buf, sizeof buf - 1);
      if (n > 0) { buf[n] = 0; ds_print("chain3 readlink", buf); }
   }

   printf("-- same SONAME, different file\n");
   h7 = op("open libsoname_a.so (SONAME libsoname.so)", "identity/libsoname_a.so");
   h8 = op("open libsoname_b.so (same SONAME, different path+content)", "identity/libsoname_b.so");
   printf("same-soname same handle: %s\n", h7 == h8 ? "yes" : "no");
   if (h8) {
      const char *(*fn)(void) = dlsym(h8, "libid_name");
      ds_print("soname_b libid (expect soname_a's)", fn ? fn() : "?");
      ds_handle_info("soname_b", h8);
   }
   /* bare-name open of the SONAME must find the already-loaded one */
   void *h9 = ds_dlopen("open bare libsoname.so NOLOAD", "libsoname.so", RTLD_NOW | RTLD_NOLOAD);
   printf("bare soname same handle: %s\n", h9 == h7 ? "yes" : "no");

   printf("-- dlclose and reopen via other link\n");
   if (h1) dlclose(h1);
   if (h2) dlclose(h2);
   void *h10 = op("reopen libhl2.so after close", "identity/libhl2.so");
   if (h10) ds_handle_info("reopened", h10);

   ds_leakscan("end");
   return 0;
}
