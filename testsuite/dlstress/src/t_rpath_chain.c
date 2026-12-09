/*
 * DT_RPATH vs DT_RUNPATH transitive search semantics.
 *
 * Layout (all under rpathchain/):
 *    exe_rpath     : main with DT_RPATH   = rpathchain/exe_dir
 *    exe_runpath   : main with DT_RUNPATH = rpathchain/exe_dir
 *    libA.so       : in rpathchain/a_dir, NEEDS libB.so, has RUNPATH = rpathchain/b_dir
 *    libB.so       : in rpathchain/b_dir, NEEDS libC.so, NO rpath/runpath
 *    libC.so       : only in rpathchain/exe_dir
 *
 * Native glibc rule: DT_RPATH of the executable applies to every object's
 * dependency search (when the loading object has no RUNPATH); DT_RUNPATH only
 * applies to the direct dependencies of the object that carries it.  Therefore
 *    exe_rpath   : A found via exe RPATH? no (A in a_dir), so A found via
 *                  LD_LIBRARY_PATH (runner sets to a_dir).  B found via A's
 *                  RUNPATH.  C: B has no RUNPATH, so exe's DT_RPATH is
 *                  consulted -> found.  Load succeeds.
 *    exe_runpath : identical up to C; B has no RUNPATH, exe's DT_RUNPATH does
 *                  not apply to B's deps -> C NOT found. dlopen fails.
 *
 * Both outcomes (and the exact dlerror text) must match under spindle.
 * The main also dlopens the chain by bare name, with a second dlopen via an
 * absolute path to b_dir/libB.so (a *different* search for libC: now the
 * caller is main, so exe RUNPATH *does* apply).
 */
#include "dlstress.h"

int main(int argc, char **argv)
{
   void *h, *hb;
   int (*fn)(void);
   char p[4096];
   ds_init(argc, argv);

   printf("exe flavor: %s\n", EXE_FLAVOR);
   h = ds_dlopen("dlopen libA.so", "libA.so", RTLD_NOW);
   if (h) {
      fn = (int (*)(void)) dlsym(h, "libid_call_dep");
      printf("A->B->C chain returns %d\n", fn ? fn() : -1);
      ds_handle_info("A", h);
   }
   snprintf(p, sizeof p, "%s/rpathchain/b_dir/libB.so", BUILDDIR);
   hb = ds_dlopen("dlopen b_dir/libB.so by path", p, RTLD_NOW);
   if (hb) {
      fn = (int (*)(void)) dlsym(hb, "libB_call_dep");
      printf("B->C returns %d\n", fn ? fn() : -1);
   }
   /* C by bare name from main: found via exe RPATH or RUNPATH either way */
   h = ds_dlopen("dlopen libC.so", "libC.so", RTLD_NOW);
   if (h) ds_handle_info("C", h);
   ds_leakscan("end");
   return 0;
}
