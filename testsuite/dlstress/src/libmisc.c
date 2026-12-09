/* libs for t_misc_exe */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stddef.h>

#ifdef MISC_EXESTUB
/* link-time stand-in for the executable; never loaded at run time */
int exe_exported_fn(void) { return -1; }
#endif

#ifdef MISC_NEEDSEXE
extern int exe_exported_fn(void);
int call_exe(void) { return exe_exported_fn(); }
#endif

#ifdef MISC_PRELOAD
const char *ds_preload_marker(void)
{
   Dl_info info; struct link_map *map = NULL;
   if (dladdr1((void *) ds_preload_marker, &info, (void **) &map, RTLD_DL_LINKMAP) && map)
      return map->l_name;
   return "?";
}
#endif

#ifdef MISC_IETLS
/* 64 KiB of initial-exec TLS per lib; the static TLS surplus is finite */
static __thread char ietls[65536] __attribute__((tls_model("initial-exec")));
int ietls_touch(void) { ietls[0] = 1; return ietls[0]; }
#endif
