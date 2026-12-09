/*
 * dlerror() text fidelity.  Every message glibc produces embeds the path it
 * tried; spindle must return the original path (and the same errno text) for
 * each failure mode:
 *
 *   ENOENT                      nonexistent file
 *   EACCES                      lib with mode 0000 / 0111 / in an 0111 dir
 *   ENOTDIR                     path through a regular file
 *   EISDIR / wrong file type    a directory named lib.so
 *   invalid ELF header          text file named .so
 *   file too short              truncated ELF
 *   wrong ELF class             32-bit library (if -m32 works) or hand-made
 *   missing NEEDED              lib whose dep does not exist
 *   undefined symbol            RTLD_NOW on lib with unresolved reference
 *   version not found           lib requiring symbol version not provided
 *   cannot dynamically load executable
 *   ELF load command alignment  corrupted p_align
 *   NOOPEN                      -z noopen
 *   ELOOP                       symlink loop
 *   ENAMETOOLONG                path > PATH_MAX
 *   empty string                dlopen("")
 *   dlsym miss                  message mentions handle path
 *   dlclose twice / bogus handle
 *   failed dlmopen into invalid namespace
 */
#include "dlstress.h"

static void t(const char *label, const char *path, int flags)
{
   void *h = dlopen(path, flags);
   const char *e = h ? NULL : dlerror();
   printf("%s: %s\n", label, h ? "OK (unexpected?)" : e ? e : "(no message)");
   /* a second dlerror() must return NULL */
   if (!h) printf("  second dlerror null: %s\n", dlerror() == NULL ? "yes" : "no");
   if (h) dlclose(h);
}

int main(int argc, char **argv)
{
   char longp[8192];
   ds_init(argc, argv);

   t("ENOENT abs", ds_bpath("dlerror/nope.so"), RTLD_NOW);
   t("ENOENT bare", "libdoesnotexist_dlstress.so", RTLD_NOW);
   t("ENOENT relative", "./dlerror/nope.so", RTLD_NOW);
   t("EACCES mode 0000", ds_bpath("dlerror/libperm0000.so"), RTLD_NOW);
   t("EACCES mode 0111", ds_bpath("dlerror/libperm0111.so"), RTLD_NOW);
   t("mode 0444 (readable, not executable)", ds_bpath("dlerror/libperm0444.so"), RTLD_NOW);
   t("lib in mode 0111 dir", ds_bpath("dlerror/dir0111/libok.so"), RTLD_NOW);
   t("lib in mode 0000 dir", ds_bpath("dlerror/dir0000/libok.so"), RTLD_NOW);
   t("ENOTDIR through file", ds_bpath("dlerror/libtext.so/x.so"), RTLD_NOW);
   t("directory named .so", ds_bpath("dlerror/libdir.so"), RTLD_NOW);
   t("text file named .so", ds_bpath("dlerror/libtext.so"), RTLD_NOW);
   t("empty file", ds_bpath("dlerror/libempty.so"), RTLD_NOW);
   t("truncated ELF (64 bytes)", ds_bpath("dlerror/libtrunc64.so"), RTLD_NOW);
   t("truncated ELF (512 bytes)", ds_bpath("dlerror/libtrunchalf.so"), RTLD_NOW);
   t("wrong ELF class", ds_bpath("dlerror/libclass32.so"), RTLD_NOW);
   t("wrong machine", ds_bpath("dlerror/libmachine.so"), RTLD_NOW);
   t("bad p_align", ds_bpath("dlerror/libbadalign.so"), RTLD_NOW);
   t("missing NEEDED", ds_bpath("dlerror/libmissingdep.so"), RTLD_NOW);
   t("missing NEEDED with $ORIGIN", ds_bpath("dlerror/libmissingorigin.so"), RTLD_NOW);
   t("undefined symbol NOW", ds_bpath("dlerror/libundef.so"), RTLD_NOW);
   t("undefined symbol LAZY (loads)", ds_bpath("dlerror/libundef.so"), RTLD_LAZY);
   t("undefined data symbol LAZY (fails)", ds_bpath("dlerror/libundefdata.so"), RTLD_LAZY);
   t("version not found", ds_bpath("dlerror/libneedver.so"), RTLD_NOW);
   t("executable (PIE)", ds_bpath("dlerror/exe_pie"), RTLD_NOW);
   t("executable (no PIE)", ds_bpath("dlerror/exe_nopie"), RTLD_NOW);
   t("static executable", ds_bpath("dlerror/exe_static"), RTLD_NOW);
   t("noopen", ds_bpath("dlerror/libnoopen.so"), RTLD_NOW);
   t("ELOOP", ds_bpath("dlerror/loop1.so"), RTLD_NOW);
   t("dangling symlink", ds_bpath("dlerror/dangling.so"), RTLD_NOW);
   memset(longp, 'a', sizeof longp - 1); longp[sizeof longp - 1] = 0;
   memcpy(longp, "/tmp/", 5);
   t("ENAMETOOLONG", longp, RTLD_NOW);
   t("empty string", "", RTLD_NOW);
   t("just a slash", "/", RTLD_NOW);
   t("dot", ".", RTLD_NOW);
   t("/dev/null", "/dev/null", RTLD_NOW);
   t("/proc/self/exe as lib", "/proc/self/exe", RTLD_NOW);
   t("/proc/self/maps", "/proc/self/maps", RTLD_NOW);
   t("bogus flags 0", ds_bpath("dlerror/libok.so"), 0);
   {
      void *h = dlopen(ds_bpath("dlerror/libok.so"), RTLD_NOW);
      if (h) {
         void *s = dlsym(h, "no_such_symbol_xyz");
         printf("dlsym miss: %s\n", s ? "found?!" : dlerror());
         dlclose(h);
         printf("dlclose ok\n");
      }
   }
   {
      void *h = dlmopen(99, ds_bpath("dlerror/libok.so"), RTLD_NOW);
      printf("dlmopen bad lmid: %s\n", h ? "ok?!" : dlerror());
   }
   ds_leakscan("end");
   return 0;
}
