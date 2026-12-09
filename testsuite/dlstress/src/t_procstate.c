/*
 * Hostile process state before/around library loads.
 *
 *   - RLIMIT_NOFILE lowered to a handful of fds, then dlopen (spindle needs
 *     fds for its own communication; it hides them from the app but they
 *     still count against the limit)
 *   - close every fd we can see in /proc/self/fd (including spindle's hidden
 *     ones, by number) then dlopen; also close_range(3, ~0) and closefrom(3)
 *   - dup2 over a low fd that spindle may be using
 *   - chdir("/") and dlopen relative
 *   - umask 0777 then dlopen (cache files created with restrictive mode?)
 *   - SIGCHLD set to SIG_IGN (affects wait() of helper processes)
 *   - all signals blocked
 *   - alarm() firing (EINTR) repeatedly during dlopen
 *   - 16 threads doing dlopen/dlclose of distinct libs concurrently while the
 *     main thread forks+execs a child that dlopens
 *   - fork from inside a constructor; child dlopens
 *   - dlopen from a signal handler (not async-signal-safe, but people do it)
 *   - setenv("LD_LIBRARY_PATH") at runtime must have no effect on search
 *   - very deep recursion (small remaining stack) when calling dlopen
 */
#include "dlstress.h"
#include <pthread.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <dirent.h>

static void try(const char *label, const char *rel)
{
   void *h = ds_dlopen(label, ds_bpath(rel), RTLD_NOW);
   if (h) { const char *(*fn)(void) = dlsym(h, "libid_name"); ds_print("  which", fn ? fn() : "?"); }
}

static void close_all_visible(void)
{
   DIR *d = opendir("/proc/self/fd");
   struct dirent *e;
   int fds[4096], n = 0, i;
   if (!d) return;
   while ((e = readdir(d)) != NULL) {
      int fd = atoi(e->d_name);
      if (e->d_name[0] == '.' || fd <= 2 || fd == dirfd(d)) continue;
      if (n < 4096) fds[n++] = fd;
   }
   closedir(d);
   for (i = 0; i < n; i++) close(fds[i]);
   printf("closed %d visible fds\n", n);
}

static void *thr(void *arg)
{
   int id = (int) (long) arg, i;
   char rel[64];
   for (i = 0; i < 20; i++) {
      snprintf(rel, sizeof rel, "procstate/libps_t%d.so", id % 8);
      void *h = dlopen(ds_bpath(rel), RTLD_NOW);
      if (h) dlclose(h);
      else { printf("thread %d dlopen failed: %s\n", id, dlerror()); break; }
   }
   return NULL;
}

static volatile int alarms;
static void on_alarm(int s) { (void) s; alarms++; }
static volatile void *sig_handle;
static void on_usr1(int s) { (void) s; sig_handle = dlopen(ds_bpath("procstate/libps_sig.so"), RTLD_NOW); }

static void deep(int n)
{
   char pad[4096];
   pad[0] = (char) n;
   if (n > 0) { deep(n - 1); return; }
   try("dlopen with ~small stack left", "procstate/libps_deep.so");
   (void) pad;
}

int main(int argc, char **argv)
{
   struct rlimit rl;
   pthread_t t[16];
   int i;
   ds_init(argc, argv);

   /* baseline */
   try("baseline", "procstate/libps_base.so");

   /* chdir / */
   chdir("/");
   try("after chdir /", "procstate/libps_cd.so");
   {
      void *h = ds_dlopen("relative after chdir / (expect ENOENT)", "procstate/libps_cd2.so", RTLD_NOW);
      (void) h;
   }
   chdir(BUILDDIR);

   /* umask */
   umask(0777);
   try("umask 0777", "procstate/libps_umask.so");
   umask(022);

   /* runtime LD_LIBRARY_PATH change: ignored by ld.so */
   setenv("LD_LIBRARY_PATH", ds_bpath("procstate/hidden"), 1);
   {
      void *h = ds_dlopen("bare name after setenv LD_LIBRARY_PATH (expect fail)", "libps_hidden.so", RTLD_NOW);
      (void) h;
   }

   /* signals */
   signal(SIGCHLD, SIG_IGN);
   try("SIGCHLD ignored", "procstate/libps_sigchld.so");
   signal(SIGCHLD, SIG_DFL);
   {
      sigset_t all; sigfillset(&all); sigprocmask(SIG_BLOCK, &all, NULL);
      try("all signals blocked", "procstate/libps_blocked.so");
      sigprocmask(SIG_UNBLOCK, &all, NULL);
   }
   {
      struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_alarm; sigaction(SIGALRM, &sa, NULL);
      struct itimerval it = { { 0, 1000 }, { 0, 1000 } };
      setitimer(ITIMER_REAL, &it, NULL);
      for (i = 0; i < 8; i++) {
         char rel[64]; snprintf(rel, sizeof rel, "procstate/libps_t%d.so", i);
         void *h = dlopen(ds_bpath(rel), RTLD_NOW);
         if (!h) printf("dlopen under alarm storm failed: %s\n", dlerror());
         else dlclose(h);
      }
      memset(&it, 0, sizeof it); setitimer(ITIMER_REAL, &it, NULL);
      printf("alarm storm: dlopens ok, alarms>0: %s\n", alarms > 0 ? "yes" : "no");
   }
   {
      signal(SIGUSR1, on_usr1);
      raise(SIGUSR1);
      printf("dlopen from signal handler: %s\n", sig_handle ? "ok" : "failed");
   }

   /* threads + fork/exec */
   for (i = 0; i < 16; i++) pthread_create(&t[i], NULL, thr, (void *) (long) i);
   for (i = 0; i < 4; i++) {
      pid_t p = fork();
      if (p == 0) {
         execl(ds_bpath("t_procstate_child"), "t_procstate_child", (char *) NULL);
         _exit(127);
      }
      int st; waitpid(p, &st, 0);
      printf("child %d exit %d\n", i, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
   }
   for (i = 0; i < 16; i++) pthread_join(t[i], NULL);
   printf("threads done\n");

   /* fork from constructor */
   try("lib whose ctor forks and child dlopens", "procstate/libps_forkctor.so");

   /* deep stack */
   deep(1500);   /* ~6 MB of 8 MB default */

   /* fd starvation */
   getrlimit(RLIMIT_NOFILE, &rl);
   {
      int used = 0; DIR *d = opendir("/proc/self/fd"); struct dirent *e;
      while (d && (e = readdir(d))) if (e->d_name[0] != '.') used++;
      if (d) closedir(d);
      printf("visible fds before limit: %d\n", used);
   }
   rl.rlim_cur = 6;
   setrlimit(RLIMIT_NOFILE, &rl);
   try("RLIMIT_NOFILE=6", "procstate/libps_nofile.so");
   {
      int fd = open(ds_bpath("procstate/libps_nofile2.so"), O_RDONLY);
      ds_errno("open under RLIMIT_NOFILE=6", fd >= 0 ? 0 : errno);
      if (fd >= 0) close(fd);
   }
   rl.rlim_cur = 1024;
   setrlimit(RLIMIT_NOFILE, &rl);

   /* close everything visible, then load */
   close_all_visible();
   try("after closing all visible fds", "procstate/libps_closed.so");
   /* close by sweeping numbers 3..1023, which hits spindle's hidden fds unless
      close() is filtered (it is: fd_filter returns ERR_CALL) */
   { int closed = 0; for (i = 3; i < 1024; i++) if (close(i) == 0) closed++; printf("sweep close count: %d\n", closed); }
   try("after sweep-closing 3..1023", "procstate/libps_sweep.so");
#ifdef __GLIBC__
#if DS_GLIBC_AT_LEAST(2, 34)
   close_range(3, ~0U, 0);
   try("after close_range", "procstate/libps_closerange.so");
   closefrom(3);
   try("after closefrom", "procstate/libps_closefrom.so");
#endif
#endif
   /* dup2 over low fds spindle might be using */
   { int nfd = open("/dev/null", O_RDONLY); for (i = 3; i < 64; i++) dup2(nfd, i); }
   try("after dup2 over fds 3..63", "procstate/libps_dup2.so");

   ds_leakscan("end");
   return 0;
}
