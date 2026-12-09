/* Tiny libs for t_dst; compiled with -DDSTFN=<fn name> -DDSTVAL="..." */
#include <dlfcn.h>
#include <link.h>
#define _GNU_SOURCE
const char *DSTFN(void) { return DSTVAL; }
