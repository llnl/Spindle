/*
 * Libraries with special DT_FLAGS_1 / link-time properties:
 *
 *   libfl_noopen.so    : -z noopen      dlopen must fail with specific text
 *   libfl_nodelete.so  : -z nodelete    dlclose must not unload; NOLOAD still finds it
 *   libfl_interpose.so : -z interpose   symbol lookups prefer it over earlier objects
 *   libfl_initfirst.so : -z initfirst   ctor ordering
 *   libfl_execstack.so : -z execstack   dlopen must mprotect the stack of all threads
 *   libfl_nodlopen_dep : lib whose NEEDED dep is a -z noopen library (allowed)
 *   libfl_global.so    : opened with RTLD_GLOBAL then RTLD_LOCAL promote/demote
 *   libfl_deepbind.so  : RTLD_DEEPBIND with a symbol that collides with the main exe
 *
 * Plus assorted flag combinations: RTLD_NOLOAD|RTLD_GLOBAL promotion,
 * RTLD_NODELETE at dlopen time, dlopen(NULL) + dlsym of a main-exe symbol,
 * RTLD_DEFAULT / RTLD_NEXT lookups.
 */
#include "dlstress.h"
#include <pthread.h>

int collide(void) { return 1; }            /* exported from main (-rdynamic) */

static void *thread_main(void *arg)
{
   /* a thread exists while execstack lib is loaded; glibc has to change this
      thread's stack permissions too */
   pthread_barrier_t *b = arg;
   pthread_barrier_wait(b);
   pthread_barrier_wait(b);
   return NULL;
}

int main(int argc, char **argv)
{
   void *h;
   int (*fn)(void);
   pthread_t t;
   pthread_barrier_t bar;
   ds_init(argc, argv);

   h = ds_dlopen("noopen", ds_bpath("dlflags/libfl_noopen.so"), RTLD_NOW);
   h = ds_dlopen("lib depending on noopen", ds_bpath("dlflags/libfl_nodlopen_dep.so"), RTLD_NOW);
   if (h) { fn = dlsym(h, "libid_call_dep"); printf("dep call: %d\n", fn ? fn() : -1); }
   /* now that it is loaded as a dependency, NOLOAD of the noopen lib: */
   printf("noopen lib present via NOLOAD: %s\n",
          dlopen(ds_bpath("dlflags/libfl_noopen.so"), RTLD_NOW | RTLD_NOLOAD) ? "yes" : "no");

   h = ds_dlopen("nodelete", ds_bpath("dlflags/libfl_nodelete.so"), RTLD_NOW);
   if (h) { dlclose(h); printf("nodelete after dlclose still loaded: %s\n",
                              dlopen(ds_bpath("dlflags/libfl_nodelete.so"), RTLD_NOW | RTLD_NOLOAD) ? "yes" : "no"); }

   h = ds_dlopen("plain lib with RTLD_NODELETE flag", ds_bpath("dlflags/libfl_plain.so"), RTLD_NOW | RTLD_NODELETE);
   if (h) { dlclose(h); printf("RTLD_NODELETE after dlclose still loaded: %s\n",
                              dlopen(ds_bpath("dlflags/libfl_plain.so"), RTLD_NOW | RTLD_NOLOAD) ? "yes" : "no"); }

   h = ds_dlopen("interpose", ds_bpath("dlflags/libfl_interpose.so"), RTLD_NOW | RTLD_GLOBAL);
   {
      void *h2 = ds_dlopen("victim (looks up 'interposed_fn')", ds_bpath("dlflags/libfl_victim.so"), RTLD_NOW);
      if (h2) { fn = dlsym(h2, "victim_call"); printf("victim sees: %d (interposed=42, own=1)\n", fn ? fn() : -1); }
   }

   h = ds_dlopen("initfirst", ds_bpath("dlflags/libfl_initfirst.so"), RTLD_NOW);

   pthread_barrier_init(&bar, NULL, 2);
   pthread_create(&t, NULL, thread_main, &bar);
   pthread_barrier_wait(&bar);
   h = ds_dlopen("execstack (with live thread)", ds_bpath("dlflags/libfl_execstack.so"), RTLD_NOW);
   if (h) { fn = dlsym(h, "libid_fn"); printf("execstack fn: %d\n", fn ? fn() : -1); }
   pthread_barrier_wait(&bar);
   pthread_join(t, NULL);

   h = ds_dlopen("deepbind", ds_bpath("dlflags/libfl_deepbind.so"), RTLD_NOW | RTLD_DEEPBIND);
   if (h) { fn = dlsym(h, "deepbind_call"); printf("deepbind sees collide()=%d (own=2, main=1)\n", fn ? fn() : -1); }
   h = ds_dlopen("same lib without deepbind", ds_bpath("dlflags/libfl_deepbind2.so"), RTLD_NOW);
   if (h) { fn = dlsym(h, "deepbind_call"); printf("non-deepbind sees collide()=%d (own=2, main=1)\n", fn ? fn() : -1); }

   /* local -> global promotion */
   h = ds_dlopen("local open", ds_bpath("dlflags/libfl_global.so"), RTLD_NOW | RTLD_LOCAL);
   printf("global_fn visible in RTLD_DEFAULT after LOCAL: %s\n", dlsym(RTLD_DEFAULT, "global_fn") ? "yes" : "no");
   h = ds_dlopen("promote with NOLOAD|GLOBAL", ds_bpath("dlflags/libfl_global.so"), RTLD_NOW | RTLD_NOLOAD | RTLD_GLOBAL);
   printf("global_fn visible after promotion: %s\n", dlsym(RTLD_DEFAULT, "global_fn") ? "yes" : "no");

   /* main program handle */
   h = dlopen(NULL, RTLD_NOW);
   printf("dlopen(NULL) finds collide: %s\n", dlsym(h, "collide") ? "yes" : "no");
   ds_handle_info("main", h);
   printf("RTLD_NEXT printf found: %s\n", dlsym(RTLD_NEXT, "printf") ? "yes" : "no");

   /* dlopen the executable by its own path and by /proc/self/exe: glibc
      refuses (ET_EXEC/PIE cannot be dlopened) with a specific message */
   h = ds_dlopen("dlopen argv0", argv[0], RTLD_NOW);
   h = ds_dlopen("dlopen /proc/self/exe", "/proc/self/exe", RTLD_NOW);

   ds_leakscan("end");
   return 0;
}
