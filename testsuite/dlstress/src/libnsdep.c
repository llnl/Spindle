/* dependency of libns_a/libns_b (t_dlmopen) */
static int calls;
int ns_dep_fn(void) { return ++calls; }
