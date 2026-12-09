/*
 * Loading libraries through file-descriptor paths and *at() calls.
 *
 *   dlopen("/proc/self/fd/N")       with N from open(), open(O_PATH), openat()
 *   dlopen("/dev/fd/N")
 *   dlopen("/proc/self/cwd/rel")
 *   dlopen("/proc/<pid>/fd/N") spelled with the numeric pid
 *   dlopen of a library whose NEEDED dep is "$ORIGIN/libfd_dep.so" when the
 *      library itself was opened via /proc/self/fd (origin == /proc/self/fd)
 *   fstat()/fstatat()/readlinkat() through the fd afterwards
 *   dlopen via fd after the file name has been unlink()ed? -> no: files
 *      changing is out of contract.  Instead: fd kept open across fork/exec
 *      and dlopened in the child (fd is inherited; /proc/self/fd/N in child).
 */
#include "dlstress.h"
#include <sys/wait.h>

static void fdinfo(const char *label, int fd)
{
   char p[64], target[4096];
   ssize_t n;
   struct stat a, b;
   snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
   n = readlink(p, target, sizeof target - 1);
   if (n > 0) { target[n] = 0; ds_print(label, target); }
   else ds_errno(label, errno);
   n = readlinkat(AT_FDCWD, p, target, sizeof target - 1);
   if (n > 0) { target[n] = 0; char l[256]; snprintf(l, sizeof l, "%s (readlinkat)", label); ds_print(l, target); }
   if (fstat(fd, &a) == 0 && stat(target, &b) == 0) {
      char l[256]; snprintf(l, sizeof l, "%s fstat vs stat(target)", label);
      ds_cmp_stat(l, &a, &b);
   }
   if (fstatat(AT_FDCWD, p, &a, 0) == 0 && fstat(fd, &b) == 0) {
      char l[256]; snprintf(l, sizeof l, "%s fstatat(fdpath) vs fstat", label);
      ds_cmp_stat(l, &a, &b);
   }
}

int main(int argc, char **argv)
{
   const char *lib = ds_bpath("fdopen/libfd_main.so");
   const char *(*fn)(void);
   char p[128];
   int fd, pfd, dfd;
   void *h;
   ds_init(argc, argv);

   fd = open(lib, O_RDONLY);
   printf("open: %s\n", fd >= 0 ? "ok" : "fail");
   fdinfo("fd link", fd);
   snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
   h = ds_dlopen("dlopen /proc/self/fd/N", p, RTLD_NOW);
   if (h) {
      ds_handle_info("fd-lib", h);
      fn = dlsym(h, "libid_name"); ds_print("libid", fn ? fn() : "?");
      fn = dlsym(h, "libid_self_lname"); ds_print("self l_name", fn ? fn() : "?");
      fn = dlsym(h, "libid_self_fname"); ds_print("self dladdr", fn ? fn() : "?");
      int (*dep)(void) = dlsym(h, "libid_call_dep");
      printf("call $ORIGIN dep: %d\n", dep ? dep() : -1);
      ds_check_mapped("fd-lib mapped by real path", lib);
      ds_check_mapped("fd-lib mapped by fd path", p);
   }
   /* a second dlopen by real path must dedup to the same object */
   void *h2 = ds_dlopen("dlopen real path", lib, RTLD_NOW);
   printf("fd-path and real-path same handle: %s\n", h == h2 ? "yes" : "no");

   /* /dev/fd */
   snprintf(p, sizeof p, "/dev/fd/%d", fd);
   void *h3 = ds_dlopen("dlopen /dev/fd/N", p, RTLD_NOW);
   printf("/dev/fd same handle: %s\n", h3 == h ? "yes" : "no");

   /* numeric pid */
   snprintf(p, sizeof p, "/proc/%d/fd/%d", (int) getpid(), fd);
   void *h4 = ds_dlopen("dlopen /proc/<pid>/fd/N", p, RTLD_NOW);
   printf("/proc/pid/fd same handle: %s\n", h4 == h ? "yes" : "no");

   /* O_PATH fd */
   pfd = open(ds_bpath("fdopen/libfd_second.so"), O_PATH);
   fdinfo("O_PATH fd link", pfd);
   snprintf(p, sizeof p, "/proc/self/fd/%d", pfd);
   void *h5 = ds_dlopen("dlopen O_PATH /proc/self/fd/N", p, RTLD_NOW);
   if (h5) { fn = dlsym(h5, "libid_name"); ds_print("O_PATH libid", fn ? fn() : "?"); ds_handle_info("opath", h5); }

   /* openat relative to a directory fd */
   dfd = open(ds_bpath("fdopen"), O_RDONLY | O_DIRECTORY);
   int afd = openat(dfd, "libfd_third.so", O_RDONLY);
   printf("openat: %s\n", afd >= 0 ? "ok" : "fail");
   fdinfo("openat fd link", afd);
   snprintf(p, sizeof p, "/proc/self/fd/%d", afd);
   void *h6 = ds_dlopen("dlopen openat fd", p, RTLD_NOW);
   if (h6) { fn = dlsym(h6, "libid_name"); ds_print("openat libid", fn ? fn() : "?"); }
   {
      struct stat a, b;
      if (fstatat(dfd, "libfd_third.so", &a, 0) == 0 && stat(ds_bpath("fdopen/libfd_third.so"), &b) == 0)
         ds_cmp_stat("fstatat(dirfd) vs stat", &a, &b);
      char t[4096];
      ssize_t n = readlinkat(dfd, "libfd_link.so", t, sizeof t - 1);
      if (n > 0) { t[n] = 0; ds_print("readlinkat(dirfd, symlink)", t); } else ds_errno("readlinkat(dirfd)", errno);
      n = readlinkat(dfd, "libfd_third.so", t, sizeof t - 1);
      ds_errno("readlinkat(dirfd, regular file)", n < 0 ? errno : 0);
   }

   /* /proc/self/cwd/ */
   if (chdir(ds_bpath("fdopen")) == 0) {
      void *h7 = ds_dlopen("dlopen /proc/self/cwd/libfd_fourth.so", "/proc/self/cwd/libfd_fourth.so", RTLD_NOW);
      if (h7) { ds_handle_info("cwd", h7); fn = dlsym(h7, "libid_name"); ds_print("cwd libid", fn ? fn() : "?"); }
   }

   /* inherited fd across fork+exec: child dlopens /proc/self/fd/N */
   if (argc > 1 && strcmp(argv[1], "--child") == 0) {
      /* not reached; see below */
   }
   int ifd = open(ds_bpath("fdopen/libfd_fifth.so"), O_RDONLY);
   pid_t pid = fork();
   if (pid == 0) {
      char fdstr[16];
      snprintf(fdstr, sizeof fdstr, "%d", ifd);
      execl(ds_bpath("t_fdopen_child"), "t_fdopen_child", fdstr, (char *) NULL);
      perror("execl");
      _exit(127);
   }
   else if (pid > 0) {
      int st;
      waitpid(pid, &st, 0);
      printf("child exit: %d\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
   }

   ds_leakscan("end");
   return 0;
}
