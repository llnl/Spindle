/* Deliberately broken libraries for t_dlerror */
#ifdef BROKEN_UNDEF
extern int dlstress_no_such_function(void);
int call_missing(void) { return dlstress_no_such_function(); }
const char *libid_name(void) { return "undef"; }
#endif
#ifdef BROKEN_UNDEFDATA
extern int dlstress_no_such_variable;
int *ptr_missing = &dlstress_no_such_variable;
const char *libid_name(void) { return "undefdata"; }
#endif
#ifdef BROKEN_VERPROVIDER
int versioned_fn(void) { return 1; }
#endif
#ifdef BROKEN_VERUSER
extern int versioned_fn(void);
int use_versioned(void) { return versioned_fn(); }
#endif
