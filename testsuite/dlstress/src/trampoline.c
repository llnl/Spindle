/* Static (or static-pie) program that just execs argv[1..].  No dynamic
   loader, so no spindle client is present in this process; the exec must
   still result in a child that spindle handles correctly (or at least the
   same way as native). */
#include <unistd.h>
#include <stdio.h>
#include <errno.h>
int main(int argc, char **argv)
{
   char exe[4096];
   ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
   exe[n > 0 ? n : 0] = 0;
   printf("[trampoline] /proc/self/exe=%s\n", exe);
   fflush(stdout);
   if (argc < 2) return 2;
   execv(argv[1], argv + 1);
   printf("[trampoline] exec failed errno=%d\n", errno);
   return 127;
}
