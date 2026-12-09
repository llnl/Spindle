/*
 * libleakcheck.so: LD_PRELOAD this into any program (including stock system
 * binaries) and it will run the leak scanners at process exit and print
 * LEAK lines to stderr.  Used by the runner for the "stock tools" tests.
 *
 * Set DLSTRESS_LEAKCHECK_AT=init to scan during the constructor as well.
 */
#include "dlstress.h"

static int saved_stdout = -1;

static void redirect_to_stderr(void)
{
   fflush(stdout);
   saved_stdout = dup(1);
   dup2(2, 1);
}

static void restore_stdout(void)
{
   fflush(stdout);
   if (saved_stdout >= 0) {
      dup2(saved_stdout, 1);
      close(saved_stdout);
      saved_stdout = -1;
   }
}

__attribute__((constructor))
static void leakcheck_init(void)
{
   const char *at = getenv("DLSTRESS_LEAKCHECK_AT");
   ds_init(0, NULL);
   if (at && strcmp(at, "init") == 0) {
      redirect_to_stderr();
      ds_leakscan("preload-init");
      restore_stdout();
   }
}

__attribute__((destructor))
static void leakcheck_fini(void)
{
   redirect_to_stderr();
   ds_leakscan("preload-exit");
   restore_stdout();
}
