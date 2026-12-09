/* A shared object that is also directly executable (like libc.so.6 is).
   Has PT_INTERP and an entry point.  Run directly by t_reexec, and also
   dlopen'd by t_misc_exe to verify both paths work. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/auxv.h>
#include <string.h>

const char interp[] __attribute__((section(".interp"))) = LDSO_PATH;

const char *libid_name(void) { return "soexe"; }
int libid_fn(void) { return 5; }

void soexe_entry(void)
{
   char exe[4096];
   ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
   const char *execfn = (const char *) getauxval(AT_EXECFN);
   exe[n > 0 ? n : 0] = 0;
   /* no libc init was run for us (entry != _start), so keep it to syscalls
      and simple string ops; printf without stdio init is unsafe */
   const char *p1 = "[so-as-exe] /proc/self/exe=";
   write(1, p1, strlen(p1)); write(1, exe, strlen(exe)); write(1, "\n", 1);
   const char *p2 = "[so-as-exe] AT_EXECFN cache=";
   write(1, p2, strlen(p2));
   write(1, (execfn && (strstr(execfn, "spindlens-dso") || strstr(execfn, "/spindle."))) ? "YES\n" : "no\n", 4);
   _exit(0);
}
