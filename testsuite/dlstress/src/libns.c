/* Namespace test library (see t_dlmopen.c).  Linked with
   -Wl,-rpath,'$ORIGIN' and NEEDED libns_dep.so. */
#define _GNU_SOURCE
#include <stdio.h>
#include <dlfcn.h>
#include <link.h>
#include <string.h>

#ifndef LIBID
#define LIBID "ns"
#endif

extern int ns_dep_fn(void);

static __thread int tls_counter = 100;

__attribute__((constructor))
static void ctor(void)
{
   Dl_info info;
   struct link_map *map = NULL;
   dladdr1((void *) ctor, &info, (void **) &map, RTLD_DL_LINKMAP);
   printf("ctor %s: dep=%d l_name_set=%s\n", LIBID, ns_dep_fn(),
          (map && map->l_name && map->l_name[0]) ? "yes" : "no");
}

int ns_tls_bump(void) { return ++tls_counter; }

const char *libid_self_lname(void)
{
   Dl_info info;
   struct link_map *map = NULL;
   if (dladdr1((void *) libid_self_lname, &info, (void **) &map, RTLD_DL_LINKMAP) && map)
      return map->l_name;
   return "(dladdr1 failed)";
}

const char *ns_dep_lname(void)
{
   Dl_info info;
   struct link_map *map = NULL;
   if (dladdr1((void *) ns_dep_fn, &info, (void **) &map, RTLD_DL_LINKMAP) && map)
      return map->l_name;
   return "(dladdr1 failed)";
}

const char *ns_libc_lname(void)
{
   Dl_info info;
   struct link_map *map = NULL;
   if (dladdr1((void *) printf, &info, (void **) &map, RTLD_DL_LINKMAP) && map)
      return map->l_name;
   return "(dladdr1 failed)";
}

/* dlopen another library from inside the namespace; it should land in the
   same namespace as this object. */
int ns_open_more(void)
{
   void *h = dlopen("libns_more.so", RTLD_NOW);
   Lmid_t mine = -2, theirs = -3;
   void *self = NULL;
   if (!h) {
      printf("  ns_open_more failed: %s\n", dlerror());
      return -1;
   }
   dlinfo(h, RTLD_DI_LMID, &theirs);
   {
      Dl_info info;
      struct link_map *map = NULL;
      dladdr1((void *) ns_open_more, &info, (void **) &map, RTLD_DL_LINKMAP);
      self = dlopen(map->l_name, RTLD_NOW | RTLD_NOLOAD);
      if (self) dlinfo(self, RTLD_DI_LMID, &mine);
   }
   return mine == theirs ? 1 : 0;
}
