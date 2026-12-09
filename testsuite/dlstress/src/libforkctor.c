/* Constructor forks; child dlopens another lib and exits; parent waits. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/wait.h>

const char *libid_name(void) { return "forkctor"; }

__attribute__((constructor))
static void ctor(void)
{
   fflush(stdout);
   pid_t p = fork();
   if (p == 0) {
      void *h = dlopen(BUILDDIR "/procstate/libps_forkchild.so", RTLD_NOW);
      if (h) { const char *(*fn)(void) = dlsym(h, "libid_name"); printf("forkctor child loaded %s\n", fn ? fn() : "?"); }
      else printf("forkctor child dlopen failed: %s\n", dlerror());
      fflush(stdout);
      _exit(h ? 0 : 1);
   }
   int st; waitpid(p, &st, 0);
   printf("forkctor child exit %d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
}
