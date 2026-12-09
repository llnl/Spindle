/* libid variant with 256 MiB of .bss */
#define _GNU_SOURCE
#define LIBID "bigbss"
#include "libid.c"
static char huge[256u * 1024 * 1024];
int touch_bss(void)
{
   /* touch a few pages across the region so a bad mapping faults */
   size_t i, sum = 0;
   for (i = 0; i < sizeof huge; i += 16u * 1024 * 1024) {
      huge[i] = (char) (i >> 20);
      sum += huge[i];
   }
   return (int) sum;
}
