/*
 * Libraries whose *directory or file name* contains the substrings spindle
 * uses to recognize libc/libdl ("libc.", "libc-", "libdl.", "libdl-").
 *
 * Spindle's client scans the link map for an l_name containing those
 * substrings to find the real libc and bind its interception table.  A
 * user library located at e.g. .../glibc-hwcaps/x86-64-v3/libfoo.so or
 * .../my-libc-build/libfoo.so (or named libcat.so, libcurl.so is fine but
 * "libc.so"-prefixed names like libc.something.so are not) is a false match.
 *
 * Each variant is a separate executable so the first crash does not hide
 * the rest; the runner invokes them in turn.
 */
#include "dlstress.h"

extern int libid_fn(void);

int main(int argc, char **argv)
{
   FILE *f;
   int fd;
   ds_init(argc, argv);
   printf("variant: %s\n", VARIANT);
   /* stdio/open/close round trip: these go through spindle's libc hooks */
   f = fopen("/proc/self/maps", "r");
   if (f) fclose(f);
   fd = open("/dev/null", O_RDONLY);
   printf("libid_fn=%d open=%s\n", libid_fn(), fd >= 0 ? "ok" : "fail");
   close(fd);
   printf("close ok\n");
   f = fopen("/dev/null", "r");
   printf("fopen=%s\n", f ? "ok" : "fail");
   if (f) fclose(f);
   printf("fclose ok\n");
   ds_leakscan("end");
   return 0;
}
