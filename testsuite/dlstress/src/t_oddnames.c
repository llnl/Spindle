/*
 * Libraries whose file names defeat extension-based heuristics.
 *
 * Spindle decides whether to redirect open()/stat()/fopen() of a path
 * by looking at the name (".so", ".so.", "lib" prefix) while dlopen always
 * goes through la_objsearch.  A program that stat()s or open()s a plugin
 * *and* dlopens it must see consistent answers.  For each name:
 *    - stat()  the file
 *    - open()+fstat() the file
 *    - dlopen it, then dlinfo/dladdr
 *    - compare the stat results with each other and with /proc/self/maps
 */
#include "dlstress.h"

static const char *names[] = {
   "oddnames/plugin.module",
   "oddnames/noext",
   "oddnames/libnoext",
   "oddnames/.hidden.so",
   "oddnames/libfoo.so.1.2.3",
   "oddnames/libfoo.so.1.2.3.bak",
   "oddnames/thing.so.d/real.so",       /* directory named *.so.d */
   "oddnames/dir.so/lib.module",        /* directory named *.so */
   "oddnames/with space.so",
   "oddnames/\xc3\xa9t\xc3\xa9.so",     /* UTF-8 name */
   "oddnames/UPPER.SO",
   "oddnames/libso",                    /* ends in "so" but not ".so" */
   "oddnames/lib.so",                   /* just "lib.so" */
   "oddnames/a.so.",                    /* trailing dot */
   "oddnames/x.py",                     /* python extension but ELF */
   "oddnames/x.pyc",                    /* .pyc but ELF */
   NULL
};

int main(int argc, char **argv)
{
   int i;
   ds_init(argc, argv);
   for (i = 0; names[i]; i++) {
      const char *p = ds_bpath(names[i]);
      struct stat st, fst;
      int fd, sr;
      void *h;
      char label[512];

      printf("== %s\n", names[i]);
      sr = stat(p, &st);
      ds_errno("  stat", sr == 0 ? 0 : errno);
      fd = open(p, O_RDONLY);
      ds_errno("  open", fd >= 0 ? 0 : errno);
      if (fd >= 0) {
         if (fstat(fd, &fst) == 0 && sr == 0)
            ds_cmp_stat("  stat vs fstat", &st, &fst);
         /* read the ELF header through the fd: must be the real contents */
         unsigned char hdr[64];
         ssize_t n = read(fd, hdr, sizeof hdr);
         printf("  read elf hdr: %s\n", (n == 64 && memcmp(hdr, "\x7f" "ELF", 4) == 0) ? "ok" : "bad");
         close(fd);
      }
      snprintf(label, sizeof label, "  dlopen");
      h = ds_dlopen(label, p, RTLD_NOW);
      if (h) {
         const char *(*fn)(void) = dlsym(h, "libid_name");
         ds_print("  libid", fn ? fn() : "?");
         ds_handle_info("  info", h);
         ds_check_mapped("  maps", p);
         /* stat again now that the lib is loaded; spindle's answer may differ
            from before the load if the file was only now relocated */
         struct stat st2;
         if (stat(p, &st2) == 0 && sr == 0)
            ds_cmp_stat("  stat before vs after load", &st, &st2);
      }
      /* Also fopen with "r" and "rb" and access() */
      FILE *f = fopen(p, "rb");
      ds_errno("  fopen", f ? 0 : errno);
      if (f) fclose(f);
      ds_errno("  access R_OK", access(p, R_OK) == 0 ? 0 : errno);
      ds_errno("  access X_OK", access(p, X_OK) == 0 ? 0 : errno);
   }
   ds_leakscan("end");
   return 0;
}
