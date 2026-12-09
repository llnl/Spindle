#include "dlstress.h"
int main(int argc, char **argv)
{
   ds_init(argc, argv);
   void *h = dlopen(ds_bpath("procstate/libps_child.so"), RTLD_NOW);
   if (!h) { printf("child dlopen failed: %s\n", dlerror()); return 1; }
   return 0;
}
