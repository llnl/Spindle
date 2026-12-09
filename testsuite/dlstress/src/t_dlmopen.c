/*
 * dlmopen namespaces.
 *
 *  - Load libns_a.so (has TLS, a constructor that introspects itself, and a
 *    NEEDED "$ORIGIN/libns_dep.so") into LM_ID_NEWLM twice -> two namespaces,
 *    two copies, two ctor runs.
 *  - Load the same lib into LM_ID_BASE; three distinct handles.
 *  - RTLD_DI_LMID on each.
 *  - Load a lib into a namespace by *bare name* using LD_LIBRARY_PATH.
 *  - dlmopen a lib that fails (missing dep) and check dlerror text.
 *  - Walk the per-namespace link maps via dlinfo(RTLD_DI_LINKMAP) and
 *    check names.
 *  - libc is loaded fresh in each new namespace: spindle explicitly refuses
 *    to relocate "a new copy of libc" (client.c) -- check the namespace's
 *    libc l_name and that printf from inside it works.
 *
 * glibc caps the number of namespaces at 16 (DL_NNS); we use ~5.
 */
#include "dlstress.h"

static void walk(const char *label, void *h)
{
   struct link_map *m = NULL;
   int n = 0;
   if (dlinfo(h, RTLD_DI_LINKMAP, &m) != 0) { printf("%s: dlinfo failed\n", label); return; }
   while (m->l_prev) m = m->l_prev;
   for (; m; m = m->l_next) {
      const char *name = m->l_name && m->l_name[0] ? m->l_name : "(empty)";
      /* print only basename to keep stable, but flag cache paths */
      const char *b = strrchr(name, '/');
      printf("%s [%d]: %s%s\n", label, n++, b ? b + 1 : name,
             ds_is_cache_path(name) ? "   <-- CACHE PATH" : "");
   }
}

int main(int argc, char **argv)
{
   const char *lib = ds_bpath("dlmopen/libns_a.so");
   void *h1, *h2, *h3, *h4, *h5;
   Lmid_t id1 = -1, id2 = -1, id3 = -1;
   int (*fn)(void);
   const char *(*sfn)(void);
   ds_init(argc, argv);

   h1 = dlmopen(LM_ID_NEWLM, lib, RTLD_NOW);
   printf("dlmopen ns1: %s\n", h1 ? "ok" : dlerror());
   h2 = dlmopen(LM_ID_NEWLM, lib, RTLD_NOW);
   printf("dlmopen ns2: %s\n", h2 ? "ok" : dlerror());
   h3 = dlmopen(LM_ID_BASE, lib, RTLD_NOW);
   printf("dlmopen base: %s\n", h3 ? "ok" : dlerror());
   printf("distinct handles: %s\n", (h1 && h2 && h3 && h1 != h2 && h2 != h3 && h1 != h3) ? "yes" : "no");
   if (h1) dlinfo(h1, RTLD_DI_LMID, &id1);
   if (h2) dlinfo(h2, RTLD_DI_LMID, &id2);
   if (h3) dlinfo(h3, RTLD_DI_LMID, &id3);
   printf("lmids: ns1!=base:%s ns2!=ns1:%s base==0:%s\n",
          id1 != id3 ? "yes" : "no", id2 != id1 ? "yes" : "no", id3 == LM_ID_BASE ? "yes" : "no");

   void *hs[3] = { h1, h2, h3 };
   const char *ls[3] = { "ns1", "ns2", "base" };
   for (int i = 0; i < 3; i++) {
      if (!hs[i]) continue;
      ds_handle_info(ls[i], hs[i]);
      fn = dlsym(hs[i], "ns_tls_bump"); printf("%s tls bump: %d %d\n", ls[i], fn ? fn() : -1, fn ? fn() : -1);
      sfn = dlsym(hs[i], "libid_self_lname"); ds_print("  self l_name", sfn ? sfn() : "?");
      sfn = dlsym(hs[i], "ns_dep_lname"); ds_print("  dep l_name", sfn ? sfn() : "?");
      sfn = dlsym(hs[i], "ns_libc_lname"); ds_print("  libc l_name in ns", sfn ? sfn() : "?");
      fn = dlsym(hs[i], "ns_open_more");  printf("  dlopen from inside ns: %d\n", fn ? fn() : -1);
      walk(ls[i], hs[i]);
   }

   /* bare name through LD_LIBRARY_PATH in a new namespace */
   h4 = dlmopen(LM_ID_NEWLM, "libns_b.so", RTLD_NOW);
   printf("dlmopen bare libns_b.so: %s\n", h4 ? "ok" : dlerror());
   if (h4) ds_handle_info("ns_b", h4);

   /* failure text in a namespace */
   h5 = dlmopen(LM_ID_NEWLM, ds_bpath("dlmopen/libns_broken.so"), RTLD_NOW);
   printf("dlmopen broken: %s\n", h5 ? "ok" : dlerror());

   /* RTLD_NOLOAD in base must not see the namespaced copies */
   printf("NOLOAD in base finds lib: %s\n", dlopen(lib, RTLD_NOW | RTLD_NOLOAD) ? "yes" : "no");

   if (h1) dlclose(h1);
   if (h2) dlclose(h2);
   printf("closed ns1 ns2\n");
   ds_leakscan("end");
   return 0;
}
