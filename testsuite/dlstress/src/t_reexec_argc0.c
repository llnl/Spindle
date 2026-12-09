/* Exec'd with argc == 0 by t_reexec.  Checks the loader and spindle's
   adjust_argv cope with an empty argv. */
#include "dlstress.h"
#include <sys/auxv.h>
int main(int argc, char **argv)
{
   char exe[4096];
   ssize_t n;
   ds_init(argc, argv);
   printf("[argc0] argc=%d argv[0]=%s\n", argc, argv[0] ? argv[0] : "(null)");
   printf("[argc0] program_invocation_name='%s'\n", program_invocation_name);
   n = readlink("/proc/self/exe", exe, sizeof exe - 1); exe[n > 0 ? n : 0] = 0;
   printf("[argc0] /proc/self/exe=%s\n", exe);
   printf("[argc0] AT_EXECFN cache=%s\n", ds_is_cache_path((const char *) getauxval(AT_EXECFN)) ? "YES" : "no");
   void *h = ds_dlopen("[argc0] dlopen $ORIGIN dep", "$ORIGIN/reexec/libreexec_dep.so", RTLD_NOW);
   (void) h;
   ds_leakscan("argc0");
   return 0;
}
