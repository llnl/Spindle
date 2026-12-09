/*
 * Miscellaneous executable-side oddities, run in one process:
 *
 *   - the executable has its own SONAME (DT_SONAME on an exe) and is
 *     linked with -Wl,-E so libs can resolve against it
 *   - the executable's own path is used for dlopen via dladdr(main) and the
 *     result compared with argv[0]/AT_EXECFN
 *   - a library NEEDS the executable by its SONAME (circular exe<->lib)
 *   - dlopen of a shared object that is also executable (libsoexe.so)
 *   - libc.so.6 dlopened by absolute path and by bare name: same handle as
 *     the already-loaded libc?  (spindle refuses to relocate "a new libc")
 *   - ld.so itself dlopened by path (allowed in glibc) -- what l_name?
 *   - vdso: dladdr on a vdso symbol and the link map entry name "linux-vdso.so.1"
 *   - dlopen("libdl.so.2") / "libpthread.so.0" (glibc >= 2.34 stubs)
 *   - LD_PRELOAD-ed library (set by runner) reports its own l_name
 *   - the program's own TLS and a library's TLS both large (static TLS
 *     surplus exhaustion: dlopen of many initial-exec TLS libs until one
 *     fails, and the failure message)
 */
#include "dlstress.h"
#include <sys/auxv.h>

int exe_exported_fn(void) { return 77; }

int main(int argc, char **argv)
{
   void *h, *h2;
   Dl_info di;
   ds_init(argc, argv);

   dladdr((void *) main, &di);
   ds_print("dladdr(main)", di.dli_fname);
   printf("dladdr(main) == argv[0]: %s\n", strcmp(di.dli_fname, argv[0]) == 0 ? "yes" : "no");
   printf("dladdr(main) == AT_EXECFN: %s\n", strcmp(di.dli_fname, (const char *) getauxval(AT_EXECFN)) == 0 ? "yes" : "no");
   printf("AT_EXECFN cache: %s\n", ds_is_cache_path((const char *) getauxval(AT_EXECFN)) ? "YES" : "no");

   h = ds_dlopen("lib that NEEDS the exe's SONAME", ds_bpath("miscexe/libneedsexe.so"), RTLD_NOW);
   if (h) { int (*fn)(void) = dlsym(h, "call_exe"); printf("lib->exe call: %d\n", fn ? fn() : -1); }

   h = ds_dlopen("dlopen libsoexe.so (executable .so)", ds_bpath("reexec/libsoexe.so"), RTLD_NOW);
   if (h) { const char *(*fn)(void) = dlsym(h, "libid_name"); ds_print("soexe libid", fn ? fn() : "?"); ds_handle_info("soexe", h); }

   h = ds_dlopen("dlopen libc.so.6 bare", "libc.so.6", RTLD_NOW);
   h2 = ds_dlopen("dlopen libc.so.6 abs", LIBC_PATH, RTLD_NOW);
   printf("libc bare == abs: %s\n", h == h2 ? "yes" : "no");
   if (h) ds_handle_info("libc", h);
   {
      void *h3 = ds_dlopen("dlopen libc NOLOAD", "libc.so.6", RTLD_NOW | RTLD_NOLOAD);
      printf("libc NOLOAD same: %s\n", h3 == h ? "yes" : "no");
   }
   h = ds_dlopen("dlopen ld.so by path", LDSO_PATH, RTLD_NOW);
   if (h) ds_handle_info("ld.so", h);
   h = ds_dlopen("dlopen libdl.so.2", "libdl.so.2", RTLD_NOW);
   if (h) ds_handle_info("libdl", h);
   h = ds_dlopen("dlopen libpthread.so.0", "libpthread.so.0", RTLD_NOW);
   if (h) ds_handle_info("libpthread", h);
   h = ds_dlopen("dlopen linux-vdso.so.1 (expect fail)", "linux-vdso.so.1", RTLD_NOW);
   {
      struct link_map *m;
      for (m = _r_debug.r_map; m; m = m->l_next)
         if (m->l_name && strstr(m->l_name, "vdso")) ds_print("vdso l_name", m->l_name);
   }
   {
      void *p = dlsym(RTLD_DEFAULT, "ds_preload_marker");
      printf("LD_PRELOAD lib present: %s\n", p ? "yes" : "no");
      if (p) { const char *(*fn)(void) = p; ds_print("preload self l_name", fn()); }
   }

   /* static TLS exhaustion: keep loading initial-exec TLS libs until failure */
   {
      int i, loaded = 0;
      for (i = 0; i < 40; i++) {
         char rel[64]; snprintf(rel, sizeof rel, "miscexe/libietls%d.so", i);
         void *t = dlopen(ds_bpath(rel), RTLD_NOW);
         if (!t) { printf("IE-TLS lib %d failed: %s\n", i, dlerror()); break; }
         loaded++;
      }
      printf("IE-TLS libs loaded before failure: %d\n", loaded);
   }
   ds_leakscan("end");
   return 0;
}
