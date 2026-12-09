/* Small libs for t_dlflags; selected by -D. */
#include <stdio.h>

#ifdef FL_INTERPOSE
int interposed_fn(void) { return 42; }
const char *libid_name(void) { return "interpose"; }
#endif

#ifdef FL_VICTIM
int interposed_fn(void) { return 1; }
int victim_call(void) { return interposed_fn(); }
const char *libid_name(void) { return "victim"; }
#endif

#ifdef FL_DEEPBIND
int collide(void) { return 2; }
int deepbind_call(void) { return collide(); }
const char *libid_name(void) { return "deepbind"; }
#endif

#ifdef FL_GLOBAL
int global_fn(void) { return 3; }
const char *libid_name(void) { return "global"; }
#endif
