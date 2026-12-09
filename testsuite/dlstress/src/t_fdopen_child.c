/* Child of t_fdopen: argv[1] is an inherited fd open on a library. */
#include "dlstress.h"

int main(int argc, char **argv)
{
   char p[64], target[4096];
   ssize_t n;
   void *h;
   ds_init(argc, argv);
   if (argc < 2) return 2;
   snprintf(p, sizeof p, "/proc/self/fd/%s", argv[1]);
   n = readlink(p, target, sizeof target - 1);
   if (n > 0) { target[n] = 0; ds_print("child inherited fd link", target); }
   h = ds_dlopen("child dlopen inherited fd", p, RTLD_NOW);
   if (h) {
      const char *(*fn)(void) = dlsym(h, "libid_name");
      ds_print("child libid", fn ? fn() : "?");
      ds_handle_info("child", h);
   }
   ds_leakscan("child");
   return 0;
}
