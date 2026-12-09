/* Prints what $LIB and $PLATFORM expand to on this system, one per line,
   by asking ld.so to expand them in a dlopen and parsing the error. */
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
#include <sys/auxv.h>

static void expand(const char *tok)
{
   char req[256];
   const char *err;
   char *end;
   snprintf(req, sizeof req, "/%s/__dlstress_dst_probe__.so", tok);
   dlopen(req, RTLD_NOW);
   err = dlerror();
   /* "/<expanded>/__dlstress_dst_probe__.so: cannot open shared object file..." */
   if (!err || err[0] != '/') { puts("lib"); return; }
   end = strstr(err, "/__dlstress_dst_probe__.so");
   if (!end) { puts("lib"); return; }
   printf("%.*s\n", (int) (end - err - 1), err + 1);
}

int main(void)
{
   expand("$LIB");
   expand("$PLATFORM");
   return 0;
}
