/* Constructor/IFUNC/destructor introspection libs for t_ctor_introspect.
   Select with -DCI_CTOR / -DCI_IFUNC / -DCI_IFUNC2 / -DCI_IFUNC3 / -DCI_DTOR / -DCI_TLSINIT */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>

static int is_cache(const char *s)
{
   return s && (strstr(s, "spindlens-dso") || strstr(s, "/spindle."));
}

static const char *self_lname(void *addr)
{
   Dl_info info;
   struct link_map *map = NULL;
   if (dladdr1(addr, &info, (void **) &map, RTLD_DL_LINKMAP) && map)
      return map->l_name ? map->l_name : "(null)";
   return "(dladdr1 failed)";
}

#ifdef CI_CTOR
static char report[4096];
static int maps_leak = 0, phdr_leak = 0, rdebug_leak = 0;

static int phdr_cb(struct dl_phdr_info *i, size_t s, void *d)
{
   (void) s; (void) d;
   if (is_cache(i->dlpi_name)) phdr_leak++;
   return 0;
}

__attribute__((constructor))
static void ci_ctor(void)
{
   const char *ln = self_lname((void *) ci_ctor);
   char rp[PATH_MAX];
   char *rpres;
   char *buf = NULL; long n;
   int fd;
   void *inner;
   struct link_map *m;

   rpres = realpath(ln, rp);
   dl_iterate_phdr(phdr_cb, NULL);
   for (m = _r_debug.r_map; m; m = m->l_next)
      if (is_cache(m->l_name)) rdebug_leak++;
   fd = open("/proc/self/maps", O_RDONLY);
   if (fd >= 0) {
      buf = malloc(1 << 20);
      n = read(fd, buf, (1 << 20) - 1);
      if (n > 0) { buf[n] = 0; maps_leak = is_cache(buf); }
      close(fd);
   }
   /* nested load from inside a constructor */
   inner = dlopen("libci_inner.so", RTLD_NOW);
   snprintf(report, sizeof report,
            "ctor l_name cache=%s realpath=%s realpath-cache=%s phdr-leaks=%d rdebug-leaks=%d maps-leak=%d inner=%s",
            is_cache(ln) ? "YES" : "no",
            rpres ? "ok" : "fail",
            is_cache(rpres) ? "YES" : "no",
            phdr_leak, rdebug_leak, maps_leak,
            inner ? "ok" : dlerror());
   printf("libci_ctor ctor ran; inner l_name cache=%s\n",
          inner ? (is_cache(self_lname(dlsym(inner, "libid_name"))) ? "YES" : "no") : "n/a");
   free(buf);
}

const char *ci_ctor_report(void) { return report; }
#endif

#if defined(CI_IFUNC) || defined(CI_IFUNC2) || defined(CI_IFUNC3)
#ifdef CI_IFUNC
#define FN ifunc_fn
#define SAW ifunc_resolver_saw
#define IMPL_A ifunc_impl_a
#define RES ifunc_resolve
#elif defined(CI_IFUNC2)
#define FN ifunc2_fn
#define SAW ifunc2_resolver_saw
#define IMPL_A ifunc2_impl_a
#define RES ifunc2_resolve
#else
#define FN ifunc3_fn
#define SAW ifunc3_resolver_saw
#define IMPL_A ifunc3_impl_a
#define RES ifunc3_resolve
#endif
static char saw[PATH_MAX] = "(resolver not run)";
static const char *IMPL_A(void) { return "impl_a"; }
static void *RES(void)
{
   /* dladdr inside an IFUNC resolver: the object is only partially
      relocated at this point; glibc docs discourage this but real code
      (e.g. libgcc/cpu feature probes) sometimes does similar things. */
   const char *ln = self_lname((void *) RES);
   snprintf(saw, sizeof saw, "cache=%s empty=%s", is_cache(ln) ? "YES" : "no",
            (ln && ln[0]) ? "no" : "yes");
   return (void *) IMPL_A;
}
const char *FN(void) __attribute__((ifunc(
#ifdef CI_IFUNC
   "ifunc_resolve"
#elif defined(CI_IFUNC2)
   "ifunc2_resolve"
#else
   "ifunc3_resolve"
#endif
)));
const char *SAW(void) { return saw; }
#endif

#ifdef CI_DTOR
__attribute__((destructor))
static void ci_dtor(void)
{
   void *late = dlopen("libci_late.so", RTLD_NOW);
   int fd = open("/proc/self/maps", O_RDONLY);
   char *buf = malloc(1 << 20);
   long n = fd >= 0 ? read(fd, buf, (1 << 20) - 1) : -1;
   if (n > 0) buf[n] = 0; else buf[0] = 0;
   printf("dtor: late dlopen=%s maps-leak=%s\n", late ? "ok" : dlerror(), is_cache(buf) ? "YES" : "no");
   if (late) {
      const char *(*fn)(void) = dlsym(late, "libid_name");
      printf("dtor: late lib says %s\n", fn ? fn() : "?");
   }
   if (fd >= 0) close(fd);
   free(buf);
}
const char *libid_name(void) { return "dtor"; }
#endif

#ifdef CI_TLSINIT
static __thread int tlsv __attribute__((tls_model("initial-exec"))) = 7;
static int seen_in_ctor;
__attribute__((constructor))
static void ci_tls_ctor(void) { seen_in_ctor = tlsv; tlsv += 10; }
int ci_tls_value(void) { return seen_in_ctor * 100 + tlsv; }
#endif
