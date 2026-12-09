/*
 * DT_FILTER and DT_AUXILIARY.
 *
 *   libfilter.so   : linked with -Wl,-F,libfiltee.so ; defines nothing,
 *                    all symbol lookups are forwarded to the filtee which
 *                    is loaded (as if NEEDED) when libfilter.so loads.
 *   libaux.so      : linked with -Wl,-f,libauxfiltee.so ; defines aux_fn()
 *                    itself, but if libauxfiltee.so can be found it is
 *                    loaded and its aux_fn() is preferred.  If the filtee
 *                    cannot be found the auxiliary is silently ignored.
 *   libauxmissing.so : -Wl,-f,libdoesnotexist.so ; must silently fall back.
 *
 * Filtees are searched like NEEDED entries (LD_LIBRARY_PATH / RUNPATH).
 * The runner sets LD_LIBRARY_PATH=filter/.  This load path goes through
 * la_objsearch with the filter object as the "requesting" object.
 */
#include "dlstress.h"

int main(int argc, char **argv)
{
   void *h;
   const char *(*fn)(void);
   ds_init(argc, argv);

   h = ds_dlopen("dlopen libfilter.so", "libfilter.so", RTLD_NOW);
   if (h) {
      fn = (const char *(*)(void)) dlsym(h, "filtee_fn");
      ds_print("filtee_fn via filter", fn ? fn() : "(no sym)");
      if (fn) ds_dladdr("filtee_fn dladdr", (void *) fn);
      ds_handle_info("filter", h);
   }

   h = ds_dlopen("dlopen libaux.so", "libaux.so", RTLD_NOW);
   if (h) {
      fn = (const char *(*)(void)) dlsym(h, "aux_fn");
      ds_print("aux_fn via aux (expect from auxfiltee)", fn ? fn() : "(no sym)");
      if (fn) ds_dladdr("aux_fn dladdr", (void *) fn);
   }

   h = ds_dlopen("dlopen libauxmissing.so", "libauxmissing.so", RTLD_NOW);
   if (h) {
      fn = (const char *(*)(void)) dlsym(h, "aux_fn");
      ds_print("aux_fn via auxmissing (expect own)", fn ? fn() : "(no sym)");
      if (fn) ds_dladdr("auxmissing aux_fn dladdr", (void *) fn);
   }

   /* Lazy binding variant: with RTLD_LAZY the filtee is still loaded at
      dlopen time (glibc loads filtees eagerly), but check anyway. */
   h = ds_dlopen("dlopen libfilter.so lazy noload", "libfilter.so", RTLD_LAZY | RTLD_NOLOAD);
   printf("filtee already loaded: %s\n",
          dlopen("libfiltee.so", RTLD_LAZY | RTLD_NOLOAD) ? "yes" : "no");

   ds_leakscan("end");
   return 0;
}
