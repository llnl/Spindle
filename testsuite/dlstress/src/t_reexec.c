/*
 * Re-exec patterns.  The parent forks and execs itself (or a helper) through
 * every exec entry point we can think of; the child prints how it sees
 * itself (argv[0], AT_EXECFN, /proc/self/exe, comm, program_invocation_name,
 * dladdr(main)) and loads a library via $ORIGIN to prove the loader is in a
 * sane state.  Some of these entry points are NOT in spindle's intercept
 * table (posix_spawn, fexecve, execveat, raw syscall, system/popen), so the
 * child may start without the spindle client or with the wrong argv.
 *
 * Modes (argv[1]):
 *   --child <how>        print identity, then exit
 */
#include "dlstress.h"
#include <spawn.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <sys/auxv.h>

extern char **environ;
extern const char *libid_name(void);   /* from libreexec_dep.so, NEEDED via $ORIGIN */

static void child_report(const char *how, char **argv)
{
   char exe[4096];
   ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
   const char *execfn = (const char *) getauxval(AT_EXECFN);
   char *comm = NULL;
   Dl_info di;
   exe[n > 0 ? n : 0] = 0;
   ds_read_file("/proc/self/comm", &comm);
   if (comm) { char *nl = strchr(comm, '\n'); if (nl) *nl = 0; }
   dladdr((void *) child_report, &di);
   printf("[%s] argv0=%s\n", how, argv[0] ? argv[0] : "(null)");
   printf("[%s] AT_EXECFN cache=%s\n", how, ds_is_cache_path(execfn) ? "YES" : "no");
   printf("[%s] /proc/self/exe=%s\n", how, exe);
   printf("[%s] comm=%s\n", how, comm ? (strstr(comm, "spindlens") ? "<spindle-name>" : comm) : "?");
   printf("[%s] program_invocation_name=%s\n", how, program_invocation_name);
   printf("[%s] dladdr(main)=%s\n", how, di.dli_fname ? di.dli_fname : "(null)");
   printf("[%s] $ORIGIN dep=%s\n", how, libid_name());
   free(comm);
   ds_leakscan(how);
}

static void run(const char *how, void (*launch)(const char *how))
{
   pid_t pid = fork();
   int st;
   if (pid == 0) {
      launch(how);
      /* only reached if exec failed */
      printf("[%s] exec failed: errno=%d\n", how, errno);
      _exit(127);
   }
   waitpid(pid, &st, 0);
   printf("[%s] child status: %d\n", how, WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st));
   fflush(stdout);
}

static const char *self_path;

static void l_execv(const char *how) { char *a[] = { (char *) self_path, "--child", (char *) how, NULL }; execv(self_path, a); }
static void l_execv_procexe(const char *how) { char *a[] = { "via-proc-self-exe", "--child", (char *) how, NULL }; execv("/proc/self/exe", a); }
static void l_execve_cleanenv(const char *how) { char *a[] = { (char *) self_path, "--child", (char *) how, NULL }; char *e[] = { "PATH=/usr/bin:/bin", NULL }; execve(self_path, a, e); }
static void l_execvp_bare(const char *how) {
   /* PATH lookup of the bare name: PATH is set to BUILDDIR by runner */
   char *a[] = { "t_reexec", "--child", (char *) how, NULL }; execvp("t_reexec", a); }
static void l_execl(const char *how) { execl(self_path, "renamed-argv0", "--child", how, (char *) NULL); }
static void l_fexecve(const char *how) {
   int fd = open(self_path, O_RDONLY);
   char *a[] = { (char *) self_path, "--child", (char *) how, NULL };
   fexecve(fd, a, environ); }
static void l_fexecve_opath(const char *how) {
#ifdef O_PATH
   int fd = open(self_path, O_PATH);
   char *a[] = { (char *) self_path, "--child", (char *) how, NULL };
   fexecve(fd, a, environ);
#else
   (void) how; errno = ENOSYS;
#endif
}
static void l_execveat(const char *how) {
#ifdef SYS_execveat
   int dfd = open(BUILDDIR, O_RDONLY | O_DIRECTORY);
   char *a[] = { "t_reexec", "--child", (char *) how, NULL };
   syscall(SYS_execveat, dfd, "t_reexec", a, environ, 0);
#else
   (void) how; errno = ENOSYS;
#endif
}
static void l_rawsyscall(const char *how) { char *a[] = { (char *) self_path, "--child", (char *) how, NULL }; syscall(SYS_execve, self_path, a, environ); }
static void l_posix_spawn(const char *how) {
   pid_t p; int st;
   char *a[] = { (char *) self_path, "--child", (char *) how, NULL };
   int r = posix_spawn(&p, self_path, NULL, NULL, a, environ);
   if (r != 0) { errno = r; return; }
   waitpid(p, &st, 0);
   _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 99);
}
static void l_posix_spawnp(const char *how) {
   pid_t p; int st;
   char *a[] = { "t_reexec", "--child", (char *) how, NULL };
   int r = posix_spawnp(&p, "t_reexec", NULL, NULL, a, environ);
   if (r != 0) { errno = r; return; }
   waitpid(p, &st, 0);
   _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 99);
}
static void l_system(const char *how) {
   char cmd[4200];
   snprintf(cmd, sizeof cmd, "'%s' --child %s", self_path, how);
   int r = system(cmd);
   _exit(WIFEXITED(r) ? WEXITSTATUS(r) : 99);
}
static void l_popen(const char *how) {
   char cmd[4200], line[4096];
   snprintf(cmd, sizeof cmd, "'%s' --child %s", self_path, how);
   FILE *f = popen(cmd, "r");
   while (f && fgets(line, sizeof line, f)) fputs(line, stdout);
   _exit(f ? WEXITSTATUS(pclose(f)) : 99);
}
static void l_argv_empty(const char *how) {
   /* argc == 0: exotic but legal; glibc >= 2.34 ld.so rejects for setuid only */
   char *a[] = { NULL };
   (void) how;
   execv(ds_bpath("t_reexec_argc0"), a);
}
static void l_vfork(const char *how) {
   pid_t p = vfork();
   if (p == 0) { char *a[] = { (char *) self_path, "--child", (char *) how, NULL }; execv(self_path, a); _exit(127); }
   int st; waitpid(p, &st, 0); _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 99);
}
static void l_double_fork(const char *how) {
   /* daemonize-style: fork, setsid, fork again, then exec in grandchild */
   pid_t p = fork();
   if (p == 0) {
      setsid();
      pid_t q = fork();
      if (q == 0) { char *a[] = { (char *) self_path, "--child", (char *) how, NULL }; execv(self_path, a); _exit(127); }
      int st; waitpid(q, &st, 0); _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 99);
   }
   int st; waitpid(p, &st, 0); _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 99);
}
static void l_symlink(const char *how) {
   char *a[] = { "t_reexec_link", "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_reexec_link"), a); }
static void l_hardlink(const char *how) {
   char *a[] = { "t_reexec_hard", "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_reexec_hard"), a); }
static void l_relative(const char *how) {
   chdir(BUILDDIR);
   char *a[] = { "./t_reexec", "--child", (char *) how, NULL };
   execv("./t_reexec", a); }
static void l_dotdot(const char *how) {
   chdir(ds_bpath("reexec"));
   char *a[] = { "../t_reexec", "--child", (char *) how, NULL };
   execv("../t_reexec", a); }
static void l_exec_0111(const char *how) {
   char *a[] = { "t_reexec_0111", "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_reexec_0111"), a); }
static void l_exec_script_to_self(const char *how) {
   /* shell script whose #! is this program (argv[0] = interpreter path) */
   char *a[] = { "reexec.script", (char *) how, NULL };
   execv(ds_bpath("reexec/reexec.script"), a); }
static void l_exec_shebang_env(const char *how) {
   char *a[] = { "reexec_env.script", (char *) how, NULL };
   execv(ds_bpath("reexec/reexec_env.script"), a); }
static void l_exec_ldso(const char *how) {
   char *a[] = { "/lib64/ld-linux-x86-64.so.2", (char *) self_path, "--child", (char *) how, NULL };
   execv(LDSO_PATH, a); }
static void l_exec_ldso_argv0(const char *how) {
   char *a[] = { "ld.so", "--argv0", "fake-argv0", (char *) self_path, "--child", (char *) how, NULL };
   execv(LDSO_PATH, a); }
static void l_exec_ldso_relative(const char *how) {
   chdir(BUILDDIR);
   char *a[] = { "ld.so", "./t_reexec", "--child", (char *) how, NULL };
   execv(LDSO_PATH, a); }
static void l_exec_ldso_preload(const char *how) {
   char *a[] = { "ld.so", "--preload", (char *) ds_bpath("reexec/libreexec_preload.so"), (char *) self_path, "--child", (char *) how, NULL };
   execv(LDSO_PATH, a); }
static void l_exec_ldso_libpath(const char *how) {
   char *a[] = { "ld.so", "--library-path", (char *) ds_bpath("reexec/altlib"), (char *) self_path, "--child", (char *) how, NULL };
   execv(LDSO_PATH, a); }
static void l_exec_ldso_list(const char *how) {
   (void) how;
   char *a[] = { "ld.so", "--list", (char *) self_path, NULL };
   unsetenv("DLSTRESS_REEXEC_GUARD");
   execv(LDSO_PATH, a); }
static void l_exec_trace(const char *how) {
   (void) how;
   setenv("LD_TRACE_LOADED_OBJECTS", "1", 1);
   char *a[] = { (char *) self_path, NULL };
   execv(self_path, a); }
static void l_exec_so_as_exe(const char *how) {
   /* a shared object with an entry point and PT_INTERP, run directly */
   char *a[] = { "libsoexe.so", (char *) how, NULL };
   execv(ds_bpath("reexec/libsoexe.so"), a); }
static void l_exec_static(const char *how) {
   /* static exe that in turn execs us: spindle client absent in the middle */
   char *a[] = { "t_static_trampoline", (char *) self_path, "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_static_trampoline"), a); }
static void l_exec_staticpie(const char *how) {
   char *a[] = { "t_staticpie_trampoline", (char *) self_path, "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_staticpie_trampoline"), a); }
static void l_exec_altinterp(const char *how) {
   /* same program, linked with --dynamic-linker pointing at a symlink to ld.so */
   char *a[] = { "t_reexec_altinterp", "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_reexec_altinterp"), a); }
static void l_exec_copyinterp(const char *how) {
   /* linked with --dynamic-linker pointing at a *copy* of ld.so */
   char *a[] = { "t_reexec_copyinterp", "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_reexec_copyinterp"), a); }
static void l_exec_relinterp(const char *how) {
   /* PT_INTERP is a relative path; only works when cwd is right */
   chdir(ds_bpath("reexec"));
   char *a[] = { "t_reexec_relinterp", "--child", (char *) how, NULL };
   execv(ds_bpath("reexec/t_reexec_relinterp"), a); }

int main(int argc, char **argv)
{
   ds_init(argc, argv);
   self_path = ds_bpath("t_reexec");
   /* "--child <how>" may arrive as one argv element (shebang lines are
      passed by the kernel as a single argument) or as two. */
   if (argc >= 2 && strncmp(argv[1], "--child", 7) == 0) {
      const char *how = argc >= 3 ? argv[2] : (argv[1][7] == ' ' ? argv[1] + 8 : "?");
      child_report(how, argv);
      return 0;
   }
   if (getenv("DLSTRESS_REEXEC_GUARD")) {
      printf("recursion guard tripped: argv[1]=%s\n", argc > 1 ? argv[1] : "(none)");
      return 3;
   }
   setenv("DLSTRESS_REEXEC_GUARD", "1", 1);
   if (argc >= 2 && strcmp(argv[1], "--only") == 0 && argc >= 3) {
      /* run one launcher, named, for the runner's per-case use */
   }

   struct { const char *how; void (*fn)(const char *); } cases[] = {
      { "execv", l_execv },
      { "execv-proc-self-exe", l_execv_procexe },
      { "execve-cleanenv", l_execve_cleanenv },
      { "execvp-bare", l_execvp_bare },
      { "execl-renamed-argv0", l_execl },
      { "fexecve", l_fexecve },
      { "fexecve-O_PATH", l_fexecve_opath },
      { "execveat", l_execveat },
      { "raw-syscall-execve", l_rawsyscall },
      { "posix_spawn", l_posix_spawn },
      { "posix_spawnp", l_posix_spawnp },
      { "system", l_system },
      { "popen", l_popen },
      { "argc0", l_argv_empty },
      { "vfork", l_vfork },
      { "double-fork", l_double_fork },
      { "symlink-to-exe", l_symlink },
      { "hardlink-to-exe", l_hardlink },
      { "relative-./", l_relative },
      { "relative-../", l_dotdot },
      { "mode-0111", l_exec_0111 },
      { "shebang-self", l_exec_script_to_self },
      { "shebang-env", l_exec_shebang_env },
      { "ld.so-explicit", l_exec_ldso },
      { "ld.so-argv0", l_exec_ldso_argv0 },
      { "ld.so-relative", l_exec_ldso_relative },
      { "ld.so-preload", l_exec_ldso_preload },
      { "ld.so-library-path", l_exec_ldso_libpath },
      { "ld.so-list", l_exec_ldso_list },
      { "LD_TRACE_LOADED_OBJECTS", l_exec_trace },
      { "so-as-exe", l_exec_so_as_exe },
      { "static-trampoline", l_exec_static },
      { "staticpie-trampoline", l_exec_staticpie },
      { "alt-interp-symlink", l_exec_altinterp },
      { "alt-interp-copy", l_exec_copyinterp },
      { "alt-interp-relative", l_exec_relinterp },
      { NULL, NULL }
   };
   for (int i = 0; cases[i].how; i++) {
      if (argc >= 3 && strcmp(argv[1], "--only") == 0 && strcmp(argv[2], cases[i].how) != 0)
         continue;
      run(cases[i].how, cases[i].fn);
   }
   return 0;
}
