# serial-tests: the default parallel harness needs scripts/test-driver, which this tree lacks.
AUTOMAKE_OPTIONS = serial-tests

bin_PROGRAMS = spindle-config-helper

spindle_config_helper_SOURCES = spindle-config-helper.cc

spindle_config_helper_CPPFLAGS = -I$(top_srcdir)/src/include \
                                  -I$(top_srcdir)/src/fe/startup \
                                  -I$(top_srcdir)/src/fe/logging \
                                  -I$(top_srcdir)/src/utils \
                                  -I$(top_srcdir)/src/server/cache \
                                  -I$(top_srcdir)/src/server/comlib \
                                  -I$(top_srcdir)/src/cobo \
                                  -I$(top_srcdir)/src/fe/comlib \
                                  -DPKGSYSCONFDIR=\"$(PKGSYSCONF_DIR)\" \
                                  $(MPI_CXXFLAGS)

spindle_config_helper_CXXFLAGS = $(MPI_CXXFLAGS)

spindle_config_helper_LDFLAGS = $(MPI_CXXLDFLAGS)

spindle_config_helper_LDADD = $(top_builddir)/src/fe/startup/libconfigparse.a \
                               $(top_builddir)/src/fe/logging/libspindleflogc.la \
                               -lpthread

man_MANS = man/spindle-config-helper.1

# Regression test for the python-prefix output.  Runs the freshly built helper as a
# singleton (no MPI launcher); set SPINDLE_TEST_LAUNCHER if the MPI build needs one.
TESTS = tests/python_prefix_test.sh tests/local_prefix_test.sh tests/dropped_paths_test.sh tests/unusable_paths_test.sh tests/symlink_paths_test.sh tests/mount_table_test.sh tests/parse_location_test.sh tests/fs_description_test.sh tests/exit_and_notes_test.sh tests/classification_test.sh tests/loop_device_test.sh tests/block_device_test.sh tests/overlay_layers_test.sh
AM_TESTS_ENVIRONMENT = HELPER=$(abs_builddir)/spindle-config-helper; export HELPER;
EXTRA_DIST = tests/python_prefix_test.sh tests/local_prefix_test.sh tests/dropped_paths_test.sh tests/unusable_paths_test.sh tests/symlink_paths_test.sh tests/mount_table_test.sh tests/parse_location_test.sh tests/fs_description_test.sh tests/exit_and_notes_test.sh tests/classification_test.sh tests/loop_device_test.sh tests/block_device_test.sh tests/overlay_layers_test.sh
