/* Generic identity library.  Compiled many times with different -DLIBID
   strings; used wherever a test needs "a library that says who it is". */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
#include <link.h>

#ifndef LIBID
#define LIBID "unnamed"
#endif

#define STR_(x) #x
#define STR(x) STR_(x)

static int ctor_count = 0;

__attribute__((constructor))
static void libid_ctor(void)
{
   ctor_count++;
   printf("ctor " LIBID " (count %d)\n", ctor_count);
}

__attribute__((destructor))
static void libid_dtor(void)
{
   printf("dtor " LIBID "\n");
}

const char *libid_name(void)
{
   return LIBID;
}

int libid_fn(void)
{
   return (int) strlen(LIBID);
}

/* Returns the l_name glibc has for this object, as seen from inside it. */
const char *libid_self_lname(void)
{
   Dl_info info;
   struct link_map *map = NULL;
   if (dladdr1((void *) libid_self_lname, &info, (void **) &map, RTLD_DL_LINKMAP) && map)
      return map->l_name;
   return "(dladdr1 failed)";
}

const char *libid_self_fname(void)
{
   Dl_info info;
   if (dladdr((void *) libid_self_fname, &info))
      return info.dli_fname;
   return "(dladdr failed)";
}

#ifdef LIBID_NEEDED_FN
/* When built with a dependency, call into it so the link is not dropped.
   The dependency's entry point is named by the build (e.g. libid_fn or a
   per-library *_call_dep) and this library exports its own LIBID_CALL_DEP
   so chains do not resolve back to themselves through interposition. */
extern int LIBID_NEEDED_FN(void);
#ifndef LIBID_CALL_DEP
#define LIBID_CALL_DEP libid_call_dep
#endif
int LIBID_CALL_DEP(void)
{
   return LIBID_NEEDED_FN() + 1;
}
#endif
