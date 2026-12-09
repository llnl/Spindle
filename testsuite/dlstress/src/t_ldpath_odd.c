/*
 * Degenerate LD_LIBRARY_PATH entries and relative-path dlopen variants.
 *
 * The runner launches this test with
 *   LD_LIBRARY_PATH=":BUILDDIR/odd//:.:odd/sub/..//sub/:BUILDDIR/odd/sub/"
 * (leading empty entry means cwd, doubled slashes, relative entries, a
 * trailing slash) and with cwd = BUILDDIR.
 *
 * libodd_cwd.so lives in BUILDDIR (found only via the empty entry / ".")
 * libodd_sub.so lives in BUILDDIR/odd/sub
 * libodd_top.so lives in BUILDDIR/odd
 *
 * After chdir() into BUILDDIR/odd/sub the relative entries resolve to
 * different directories: glibc re-evaluates relative LD_LIBRARY_PATH entries
 * against the *current* cwd for each dlopen.
 *
 * Then exercise relative dlopen paths: ./x, ../x, x/./y, after chdir, after
 * the cwd is renamed, and after the cwd is removed.
 */
#include "dlstress.h"
#include <sys/stat.h>

static void try(const char *label, const char *name)
{
   void *h = ds_dlopen(label, name, RTLD_NOW);
   if (h) {
      const char *(*fn)(void) = dlsym(h, "libid_name");
      ds_print("  which", fn ? fn() : "?");
      ds_handle_info("  info", h);
   }
}

int main(int argc, char **argv)
{
   char cwd[4096];
   ds_init(argc, argv);

   if (chdir(BUILDDIR) != 0) { perror("chdir BUILDDIR"); return 1; }
   try("cwd lib via empty LLP entry", "libodd_cwd.so");
   try("sub lib via trailing-slash entry", "libodd_sub.so");
   try("top lib via doubled-slash entry", "libodd_top.so");

   /* now move: relative entries ".", "odd/sub/..//sub/" re-resolve */
   if (chdir(BUILDDIR "/odd") != 0) { perror("chdir odd"); return 1; }
   /* libodd_top2.so is only findable through "." when cwd is odd/ */
   try("top2 via '.' after chdir", "libodd_top2.so");
   /* libodd_cwd2.so is only in BUILDDIR; the empty entry now points at odd/ */
   try("cwd2 (expect failure after chdir)", "libodd_cwd2.so");

   /* relative dlopen strings */
   try("./sub/libodd_sub2.so", "./sub/libodd_sub2.so");
   try("sub/./libodd_sub3.so", "sub/./libodd_sub3.so");
   try("../odd/sub/../libodd_top3.so", "../odd/sub/../libodd_top3.so");
   try("sub/../sub/../sub/libodd_sub4.so", "sub/../sub/../sub/libodd_sub4.so");
   try("./sub//libodd_sub5.so", "./sub//libodd_sub5.so");

   /* dlopen with a path through a directory symlink and ".." (lexical vs
      physical ".." resolution differ: kernel resolves physically) */
   try("sublink/../libodd_top4.so (sublink -> sub)", "sublink/../libodd_top4.so");
   try("sublink/../../libodd_top5.so", "sublink/../../libodd_top5.so");

   /* cwd renamed out from under us */
   if (chdir(BUILDDIR "/odd/movable") != 0) { perror("chdir movable"); return 1; }
   try("before rename: ./libodd_mov.so", "./libodd_mov.so");
   if (rename(BUILDDIR "/odd/movable", BUILDDIR "/odd/moved") != 0) { perror("rename"); return 1; }
   if (getcwd(cwd, sizeof cwd))
      printf("getcwd after rename ends with: %s\n", strrchr(cwd, '/'));
   try("after rename: ./libodd_mov2.so", "./libodd_mov2.so");
   try("after rename: bare libodd_mov3.so via '.'", "libodd_mov3.so");
   rename(BUILDDIR "/odd/moved", BUILDDIR "/odd/movable");

   /* cwd deleted */
   mkdir(BUILDDIR "/odd/doomed", 0755);
   if (chdir(BUILDDIR "/odd/doomed") != 0) { perror("chdir doomed"); return 1; }
   rmdir(BUILDDIR "/odd/doomed");
   printf("getcwd in deleted dir: %s\n", getcwd(cwd, sizeof cwd) ? "ok" : "fails");
   try("deleted cwd: ../libodd_top6.so", "../libodd_top6.so");
   try("deleted cwd: bare libodd_top7.so (LLP entry '.' unusable)", "libodd_top7.so");
   try("deleted cwd: absolute", BUILDDIR "/odd/libodd_top8.so");

   chdir(BUILDDIR);
   ds_leakscan("end");
   return 0;
}
