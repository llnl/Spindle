/*
 * Introspection from inside constructors, IFUNC resolvers, TLS init and
 * destructors -- i.e. code that runs before/after la_activity(CONSISTENT),
 * which is when spindle patches link_map->l_name.
 *
 *   libci_ctor.so   : ctor does dladdr1/dl_iterate_phdr/_r_debug walk/
 *                     realpath(own l_name)/open(/proc/self/maps) and also
 *                     dlopens libci_inner.so (nested load inside ctor).
 *   libci_ifunc.so  : exports ifunc_fn with an IFUNC resolver that records
 *                     its own l_name via dladdr1 at resolve time (resolver
 *                     runs during relocation, before ctors).
 *   libci_dtor.so   : destructor dlopens libci_late.so during exit() and
 *                     reads /proc/self/maps.
 *   libci_tlsinit.so: TLS var with a non-zero initializer plus
 *                     __attribute__((tls_model("initial-exec"))); accessed
 *                     from ctor.
 *   libci_preinit   : main exe with a .preinit_array entry that runs before
 *                     any library ctor and introspects.
 */
#include "dlstress.h"
#include <sys/auxv.h>
#include <elf.h>

extern const char *ifunc_fn(void);          /* IFUNC in libci_ifunc.so (NEEDED) */
extern const char *ifunc_resolver_saw(void);

static void preinit(int argc, char **argv, char **envp)
{
   (void) argc; (void) argv; (void) envp;
   /* stdout buffering is not set yet; write directly */
   /* find AT_EXECFN by walking past envp: auxv follows the env block.
      (getauxval() is not usable this early in some glibc versions.) */
   char **e = envp;
   const char *execfn = NULL;
   struct link_map *m = _r_debug.r_map;
   char buf[8192];
   int n;
   while (*e) e++;
   for (ElfW(auxv_t) *a = (ElfW(auxv_t) *) (e + 1); a->a_type != AT_NULL; a++)
      if (a->a_type == AT_EXECFN) execfn = (const char *) a->a_un.a_val;
   n = snprintf(buf, sizeof buf, "preinit: AT_EXECFN cache=%s, r_map head name empty=%s\n",
                execfn ? (ds_is_cache_path(execfn) ? "YES" : "no") : "n/a",
                (m && (!m->l_name || !m->l_name[0])) ? "yes" : "no");
   write(1, buf, n);
   for (; m; m = m->l_next)
      if (m->l_name && ds_is_cache_path(m->l_name)) {
         n = snprintf(buf, sizeof buf, "LEAK preinit _r_debug: %s\n", m->l_name);
         write(1, buf, n);
      }
}
__attribute__((section(".preinit_array"), used))
static void (*preinit_entry)(int, char **, char **) = preinit;

int main(int argc, char **argv)
{
   void *h;
   ds_init(argc, argv);

   ds_print("ifunc resolved to", ifunc_fn());
   ds_print("ifunc resolver saw l_name", ifunc_resolver_saw());
   ds_dladdr("ifunc_fn dladdr", (void *) ifunc_fn);

   h = ds_dlopen("libci_ctor.so", ds_bpath("ctor/libci_ctor.so"), RTLD_NOW);
   if (h) {
      const char *(*fn)(void) = dlsym(h, "ci_ctor_report");
      ds_print("ctor report", fn ? fn() : "?");
      ds_handle_info("ctor lib", h);
   }
   h = ds_dlopen("libci_tlsinit.so", ds_bpath("ctor/libci_tlsinit.so"), RTLD_NOW);
   if (h) {
      int (*fn)(void) = dlsym(h, "ci_tls_value");
      printf("tls value: %d\n", fn ? fn() : -1);
   }
   /* IFUNC inside a dlopen'd lib (resolver runs during dlopen relocation) */
   h = ds_dlopen("libci_ifunc2.so", ds_bpath("ctor/libci_ifunc2.so"), RTLD_NOW);
   if (h) {
      const char *(*fn)(void) = dlsym(h, "ifunc2_resolver_saw");
      ds_print("dlopen'd ifunc resolver saw", fn ? fn() : "?");
      const char *(*f2)(void) = dlsym(h, "ifunc2_fn");
      ds_print("dlopen'd ifunc result", f2 ? f2() : "?");
   }
   /* lazy variant: resolver runs on first call, not at load */
   h = ds_dlopen("libci_ifunc2.so lazy (already loaded)", ds_bpath("ctor/libci_ifunc3.so"), RTLD_LAZY);
   if (h) {
      const char *(*f2)(void) = dlsym(h, "ifunc3_fn");
      ds_print("lazy ifunc result", f2 ? f2() : "?");
      const char *(*fn)(void) = dlsym(h, "ifunc3_resolver_saw");
      ds_print("lazy ifunc resolver saw", fn ? fn() : "?");
   }
   h = ds_dlopen("libci_dtor.so", ds_bpath("ctor/libci_dtor.so"), RTLD_NOW);

   ds_leakscan("end");
   printf("calling exit()\n");
   exit(0);
}
