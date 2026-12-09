/*
 * Libraries with unusual ELF layouts.  All built from libid.c by the Makefile:
 *
 *   libelf_nosect.so   : section header table stripped (objcopy
 *                        --strip-section-headers, binutils >= 2.41; falls
 *                        back to a copy when unsupported)
 *   libelf_align2m.so  : -Wl,-z,max-page-size=0x200000 -z separate-code:
 *                        2 MiB p_align, large gaps between PT_LOADs
 *   libelf_bigbss.so   : 256 MiB of .bss (p_memsz >> p_filesz)
 *   libelf_sparse.so   : normal lib with a 64 MiB hole punched into a
 *                        trailing non-loaded section (st_blocks << st_size)
 *   libelf_trail.so    : 1 MiB of garbage appended after the ELF image
 *   libelf_tiny.so     : stripped of everything (-s, no .comment etc.)
 *   libelf_noexec.so   : PT_GNU_STACK absent entirely
 *   libelf_relro.so    : -z relro -z now with a large RELRO region
 *   libelf_textrel.so  : contains DT_TEXTREL (non-PIC code)
 *
 * For each: dlopen, call, dladdr, check mapping + inode consistency, compare
 * st_size/st_blocks with the mapped file via fstat of an open fd.
 */
#include "dlstress.h"

static const char *libs[] = {
   "oddelf/libelf_nosect.so", "oddelf/libelf_align2m.so", "oddelf/libelf_bigbss.so",
   "oddelf/libelf_sparse.so", "oddelf/libelf_trail.so", "oddelf/libelf_tiny.so",
   "oddelf/libelf_noexec.so", "oddelf/libelf_relro.so", "oddelf/libelf_textrel.so",
   NULL
};

int main(int argc, char **argv)
{
   int i;
   ds_init(argc, argv);
   for (i = 0; libs[i]; i++) {
      const char *p = ds_bpath(libs[i]);
      struct stat st;
      void *h;
      printf("== %s\n", libs[i]);
      if (stat(p, &st) != 0) { ds_errno("  stat", errno); continue; }
      printf("  size %ld, sparse: %s\n", (long) st.st_size,
             (st.st_blocks * 512 < st.st_size / 2) ? "yes" : "no");
      h = ds_dlopen("  dlopen", p, RTLD_NOW);
      if (!h) continue;
      const char *(*fn)(void) = dlsym(h, "libid_name");
      ds_print("  libid", fn ? fn() : "?");
      int (*big)(void) = dlsym(h, "touch_bss");
      if (big) printf("  touch_bss: %d\n", big());
      ds_dladdr("  dladdr", (void *) fn);
      ds_handle_info("  info", h);
      ds_check_mapped("  maps", p);
      /* compare the file as seen by an fd and by stat after load */
      int fd = open(p, O_RDONLY);
      struct stat fst, st2;
      if (fd >= 0 && fstat(fd, &fst) == 0 && stat(p, &st2) == 0) {
         ds_cmp_stat("  fstat vs stat", &fst, &st2);
         printf("  blocks fstat vs stat: %s\n", fst.st_blocks == st2.st_blocks ? "same" : "different");
         /* sanity: tail bytes readable and equal to the stat size */
         if (lseek(fd, -16, SEEK_END) >= 0) {
            char tail[16]; ssize_t n = read(fd, tail, 16);
            printf("  tail read: %ld bytes\n", (long) n);
         }
         close(fd);
      }
   }
   ds_leakscan("end");
   return 0;
}
