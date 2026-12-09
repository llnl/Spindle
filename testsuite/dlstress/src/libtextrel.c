/* Built WITHOUT -fPIC (-fno-pic -mcmodel=small) so the linker emits
   DT_TEXTREL; ld.so must mprotect the text writable during relocation. */
#include <stdio.h>
static int value = 5;
static int *ptr = &value;
const char *libid_name(void) { return "textrel"; }
int textrel_fn(void) { return *ptr + 1; }
int touch_bss(void) { return textrel_fn(); }
