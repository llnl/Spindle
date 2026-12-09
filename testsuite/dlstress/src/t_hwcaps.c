/*
 * glibc-hwcaps search: the same SONAME is installed in
 *    hwcaps/libhw.so                          (baseline, returns "base")
 *    hwcaps/glibc-hwcaps/x86-64-v2/libhw.so   (returns "v2")
 *    hwcaps/glibc-hwcaps/x86-64-v3/libhw.so   (returns "v3")
 * glibc >= 2.33 picks the best supported subdirectory for the CPU, both for
 * DT_NEEDED resolution via RUNPATH and for dlopen of a bare name via
 * LD_LIBRARY_PATH.  Spindle must relocate the *same* file glibc chose, and
 * must not confuse the three identically-named files in its cache.
 *
 * On older glibc the baseline is always chosen; the test still runs and the
 * transcripts must still match.
 */
#include "dlstress.h"

extern const char *libhw_variant(void);

int main(int argc, char **argv)
{
   void *h;
   const char *(*fn)(void);
   char path[4096];
   ds_init(argc, argv);

   /* resolved through DT_NEEDED + RUNPATH=$ORIGIN/hwcaps at link time */
   ds_print("needed variant", libhw_variant());
   ds_dladdr("needed dladdr", (void *) libhw_variant);

   /* bare-name dlopen: LD_LIBRARY_PATH is set to the hwcaps dir by the runner */
   h = ds_dlopen("dlopen libhw.so", "libhw.so", RTLD_NOW);
   if (h) {
      fn = (const char *(*)(void)) dlsym(h, "libhw_variant");
      ds_print("dlopen variant", fn ? fn() : "(no sym)");
      ds_handle_info("dlopen", h);
   }

   /* explicitly open the baseline file: should be a *different* object from
      the hwcaps one (different path, different inode) unless the CPU is too
      old for any subdir, in which case it dedups to the same object. */
   snprintf(path, sizeof path, "%s/hwcaps/libhw.so", BUILDDIR);
   void *hb = ds_dlopen("dlopen baseline path", path, RTLD_NOW);
   if (hb) {
      fn = (const char *(*)(void)) dlsym(hb, "libhw_variant");
      ds_print("baseline variant", fn ? fn() : "(no sym)");
      printf("baseline is same object as hwcaps: %s\n", hb == h ? "yes" : "no");
   }

   /* Each explicitly-pathed subdir variant must be loadable and distinct */
   snprintf(path, sizeof path, "%s/hwcaps/glibc-hwcaps/x86-64-v2/libhw.so", BUILDDIR);
   void *h2 = ds_dlopen("dlopen v2 path", path, RTLD_NOW);
   snprintf(path, sizeof path, "%s/hwcaps/glibc-hwcaps/x86-64-v3/libhw.so", BUILDDIR);
   void *h3 = ds_dlopen("dlopen v3 path", path, RTLD_NOW);
   if (h2) { fn = dlsym(h2, "libhw_variant"); ds_print("v2 variant", fn ? fn() : "?"); }
   if (h3) { fn = dlsym(h3, "libhw_variant"); ds_print("v3 variant", fn ? fn() : "?"); }
   printf("v2 same as v3: %s\n", (h2 && h2 == h3) ? "yes" : "no");

   ds_leakscan("end");
   return 0;
}
