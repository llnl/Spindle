noinst_LTLIBRARIES = libspindle_audit.la
#noinst_LTLIBRARIES += libspindle_instr.la

if SOCKETS
noinst_LTLIBRARIES += libspindlec_socket.la
endif
if PIPES
noinst_LTLIBRARIES += libspindlec_pipe.la
endif
if BITER
noinst_LTLIBRARIES += libspindlec_biter.la
endif

AM_CFLAGS = -fvisibility=hidden

AM_CPPFLAGS = -I$(top_srcdir)/../logging -I$(top_srcdir)/client_comlib -I$(top_srcdir)/../include -I$(top_srcdir)/shm_cache -I$(top_srcdir)/subaudit -I$(top_srcdir)/../utils  -I$(top_srcdir)/auditclient -I$(top_srcdir)/client -I$(top_srcdir)/crash_handler

INTERCEPT_SRCS = intercept_open.c intercept_exec.c intercept_stat.c intercept_readlink.c intercept_dir.c intercept_spindleapi.c intercept.c spindle_regex.c patch_interception.c realpath.c $(top_srcdir)/../utils/fileutil.c

BASE_SRCS = client.c \
            lookup.c should_intercept.c exec_util.c remap_exec.c \
            lookup_libc.c adjust_argv.c $(top_srcdir)/../utils/parseloc.c \
            $(top_srcdir)/../utils/getcpu.c \
            $(top_srcdir)/../utils/static_tls.c

BASE_SRCS += $(top_srcdir)/crash_handler/crash_io.c \
             $(top_srcdir)/crash_handler/crash_fmt.c \
             $(top_srcdir)/crash_handler/crash_handler.c \
             $(top_srcdir)/crash_handler/crash_lib_offset.c \
             $(top_srcdir)/crash_handler/crash_corename.c \
             $(top_srcdir)/crash_handler/crash_sigchain.c

libspindlec_socket_la_SOURCES = $(BASE_SRCS)
libspindlec_socket_la_LIBADD = $(top_builddir)/client_comlib/libclient_socket.la $(top_builddir)/logging/libspindleclogc.la $(top_builddir)/shm_cache/libshmcache.la

libspindlec_pipe_la_SOURCES = $(BASE_SRCS)
libspindlec_pipe_la_LIBADD = $(top_builddir)/client_comlib/libclient_pipe.la $(top_builddir)/logging/libspindleclogc.la $(top_builddir)/shm_cache/libshmcache.la

libspindlec_biter_la_SOURCES = $(BASE_SRCS)
libspindlec_biter_la_LIBADD = $(top_builddir)/client_comlib/libclient_biter.la $(top_builddir)/logging/libspindleclogc.la $(top_builddir)/shm_cache/libshmcache.la

libspindle_audit_la_SOURCES = $(INTERCEPT_SRCS)
libspindle_audit_la_CPPFLAGS = -DAUDIT_LIB $(AM_CPPFLAGS)

#libspindle_instr_la_SOURCES = $(INTERCEPT_SRCS)
#libspindle_instr_la_CPPFLAGS = -DINSTR_LIB -I$(top_srcdir)/instrclient $(AM_CPPFLAGS)
