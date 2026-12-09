/*
 * Dynamic string tokens other than $ORIGIN.
 *
 * Executable is linked with RUNPATH '$ORIGIN/dst/$LIB:$ORIGIN/dst/$PLATFORM'
 * and NEEDS libdst_lib.so (installed under dst/<LIB>/) and libdst_plat.so
 * (installed under dst/<PLATFORM>/).  The Makefile asks ld.so what $LIB and
 * $PLATFORM expand to on this machine and creates those directories.
 *
 * Also exercises DSTs in dlopen() strings, in LD_LIBRARY_PATH (set by the
 * runner), and the DT_NEEDED-with-slash form "$ORIGIN/dst/libneededslash.so".
 */
#include "dlstress.h"

extern const char *libid_name(void);     /* from libdst_lib.so via alias */
extern const char *dst_lib_name(void);
extern const char *dst_plat_name(void);
extern const char *dst_slash_name(void);

int main(int argc, char **argv)
{
   void *h;
   ds_init(argc, argv);

   ds_print("needed via $LIB", dst_lib_name());
   ds_dladdr("dladdr $LIB lib", (void *) dst_lib_name);
   ds_print("needed via $PLATFORM", dst_plat_name());
   ds_dladdr("dladdr $PLATFORM lib", (void *) dst_plat_name);
   ds_print("needed via $ORIGIN/slash", dst_slash_name());
   ds_dladdr("dladdr slash lib", (void *) dst_slash_name);

   /* DSTs inside dlopen strings.  $ORIGIN here is the *executable's* origin
      since the caller is the main program. */
   h = ds_dlopen("dlopen $ORIGIN/dst/$LIB/libdst_lib.so", "$ORIGIN/dst/$LIB/libdst_lib.so", RTLD_NOW);
   if (h) ds_handle_info("dl1", h);
   h = ds_dlopen("dlopen ${ORIGIN}/dst/${PLATFORM}/libdst_plat.so", "${ORIGIN}/dst/${PLATFORM}/libdst_plat.so", RTLD_NOW);
   if (h) ds_handle_info("dl2", h);
   /* DST with no slash before it is not expanded by glibc: expect failure
      with the literal string in the message. */
   h = ds_dlopen("dlopen $LIB-no-slash", "$LIBlibdst_lib.so", RTLD_NOW);
   /* A DST that is unknown should be left verbatim */
   h = ds_dlopen("dlopen $BOGUS", "$BOGUS/libdst_lib.so", RTLD_NOW);
   /* bare name found via LD_LIBRARY_PATH containing $LIB (runner sets it) */
   h = ds_dlopen("dlopen bare via LLP-with-DST", "libdst_llp.so", RTLD_NOW);
   if (h) ds_handle_info("dl5", h);

   ds_leakscan("end");
   return 0;
}
