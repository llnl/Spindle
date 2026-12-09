/* DT_FILTER / DT_AUXILIARY libs for t_filter */
#ifdef FILTEE
const char *filtee_fn(void) { return "from filtee"; }
#endif
#ifdef AUXFILTEE
const char *aux_fn(void) { return "from auxfiltee"; }
#endif
#ifdef FILTER
/* a filter must define the symbols it filters (ld needs them to exist) but
   the dynamic linker resolves them in the filtee instead */
const char *filtee_fn(void) { return "from filter itself (WRONG)"; }
#endif
#ifdef AUX
const char *aux_fn(void) { return "from aux itself"; }
#endif
