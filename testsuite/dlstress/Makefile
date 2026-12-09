# dlstress: dynamic-loading stress tests for Spindle.
#
#   make            build everything into ./build (or BUILD=/path)
#   make check      build, then run ./run_dlstress
#   make clean
#
# Everything is built out-of-source into $(BUILD) so the test tree can live on
# a filesystem spindle will relocate from.  Do NOT put BUILD under /tmp (or
# any other spindle local-prefix: /var /tmp /proc /dev /sys) or nothing gets
# relocated.
#
# Designed to be lifted into testsuite/Makefile.am later: every artifact is a
# plain file rule with no recursive make.

SRC     := $(abspath src)
COMMON  := $(abspath common)
BUILD   ?= $(abspath build)
CC      ?= gcc
PYTHON  ?= python3
SPINDLE ?= $(abspath ../../../bin/spindle)

LDSO    := $(shell $(CC) -print-prog-name=ld.so 2>/dev/null)
ifeq ($(LDSO),ld.so)
LDSO    := $(shell ldd /bin/true | awk '/ld-linux/ {print $$1}')
endif
LIBC    := $(shell ldd /bin/true | awk '/libc\.so/ {print $$3}')
GLIBC_MINOR := $(shell getconf GNU_LIBC_VERSION | awk '{split($$2,a,"."); print a[2]}')
GLIBC_GE_2_33 := $(shell test $(GLIBC_MINOR) -ge 33 && echo 1)
GLIBC_GE_2_34 := $(shell test $(GLIBC_MINOR) -ge 34 && echo 1)
HAVE_M32 := $(shell echo 'int main(){return 0;}' | $(CC) -m32 -x c -o /dev/null - 2>/dev/null && echo 1)
HAVE_STRIP_SH := $(shell objcopy --help 2>/dev/null | grep -q strip-section-headers && echo 1)
PY_INC  := $(shell $(PYTHON) -c 'import sysconfig,os;p=sysconfig.get_paths()["include"];print(p if os.path.exists(os.path.join(p,"Python.h")) else "")' 2>/dev/null)
PY_EXT  := $(shell $(PYTHON) -c 'import sysconfig;print(sysconfig.get_config_var("EXT_SUFFIX"))' 2>/dev/null)
LIB_DST := $(shell $(LDSO) --help 2>/dev/null | grep -q . && echo; $(CC) -print-multiarch >/dev/null 2>&1; \
            echo 'int main(){return 0;}' | $(CC) -x c -o $(BUILD)/.dstprobe - 2>/dev/null; \
            LD_DEBUG=libs $(BUILD)/.dstprobe 2>&1 | grep -o 'lib[a-z0-9_]*' | head -1)

CFLAGS  ?= -g -O0 -Wall
DEFS     = -DBUILDDIR='"$(BUILD)"' -DLDSO_PATH='"$(LDSO)"' -DLIBC_PATH='"$(LIBC)"' -I$(COMMON)
TESTCF   = $(CFLAGS) $(DEFS)
SO       = $(CC) $(TESTCF) -shared -fPIC
EXE      = $(CC) $(TESTCF) -o
DSLIB    = $(BUILD)/libdlstress.a
LDS      = $(DSLIB) -ldl -lpthread

# libid helper: $(call idlib, out, name, extra flags).  Commas inside the
# extra-flags argument must be written as $(C).
C := ,
idlib    = $(SO) -DLIBID='"$(2)"' -Wl,--no-as-needed $(3) -o $(1) $(SRC)/libid.c

TESTS = t_libcname_dir t_libcname_dir2 t_libcname_dir3 t_libcname_file t_libcname_file2 t_libcname_dl t_hwcaps t_dst t_rpath_chain t_filter t_ldpath_odd t_oddnames t_identity \
        t_fdopen t_dlmopen t_oddelf t_dlflags t_ctor_introspect t_dlerror \
        t_reexec t_fileid t_procstate t_realpath t_misc_exe

all: dirs $(DSLIB) $(BUILD)/libleakcheck.so $(addprefix $(BUILD)/,$(TESTS)) \
     hwcaps dst rpathchain filter odd oddnames identity fdopen dlmopen oddelf dlflags ctor \
     dlerror reexec fileid procstate realpath miscexe python libcname stock
	@echo "dlstress build complete in $(BUILD)"

check: all
	./run_dlstress

dirs:
	@mkdir -p $(BUILD)

# ---------------------------------------------------------------- common
$(DSLIB): $(COMMON)/dlstress.c $(COMMON)/dlstress.h
	$(CC) $(TESTCF) -fPIC -c -o $(BUILD)/dlstress.o $(COMMON)/dlstress.c
	ar rcs $@ $(BUILD)/dlstress.o

$(BUILD)/libleakcheck.so: $(COMMON)/leakcheck.c $(DSLIB)
	$(SO) -o $@ $(COMMON)/leakcheck.c $(DSLIB) -ldl

# ---------------------------------------------------------------- hwcaps
hwcaps: $(BUILD)/hwcaps/libhw.so $(BUILD)/hwcaps/glibc-hwcaps/x86-64-v2/libhw.so $(BUILD)/hwcaps/glibc-hwcaps/x86-64-v3/libhw.so $(BUILD)/hwcaps/glibc-hwcaps/x86-64-v4/libhw.so
$(BUILD)/hwcaps/libhw.so: $(SRC)/libhw.c
	@mkdir -p $(dir $@)
	$(SO) -DHWVARIANT='"base"' -Wl,-soname,libhw.so -o $@ $<
$(BUILD)/hwcaps/glibc-hwcaps/x86-64-v2/libhw.so: $(SRC)/libhw.c
	@mkdir -p $(dir $@)
	$(SO) -DHWVARIANT='"v2"' -Wl,-soname,libhw.so -o $@ $<
$(BUILD)/hwcaps/glibc-hwcaps/x86-64-v3/libhw.so: $(SRC)/libhw.c
	@mkdir -p $(dir $@)
	$(SO) -DHWVARIANT='"v3"' -Wl,-soname,libhw.so -o $@ $<
$(BUILD)/hwcaps/glibc-hwcaps/x86-64-v4/libhw.so: $(SRC)/libhw.c
	@mkdir -p $(dir $@)
	$(SO) -DHWVARIANT='"v4"' -Wl,-soname,libhw.so -o $@ $<
$(BUILD)/t_hwcaps: $(SRC)/t_hwcaps.c $(DSLIB) hwcaps
	$(EXE) $@ $< -L$(BUILD)/hwcaps -lhw -Wl,-rpath,'$$ORIGIN/hwcaps' -Wl,--enable-new-dtags $(LDS)

# ---------------------------------------------------------------- dst
# $LIB expands to e.g. "lib64" or "lib/x86_64-linux-gnu"; $PLATFORM to "x86_64".
# We discover both by asking the dynamic linker to expand them for us.
$(BUILD)/dst/.expansions: $(SRC)/dstprobe.c
	@mkdir -p $(BUILD)/dst
	$(EXE) $(BUILD)/dst/dstprobe $< -ldl
	$(BUILD)/dst/dstprobe > $@
dst: $(BUILD)/dst/.libs $(BUILD)/t_dst
# libneededslash.so gets a SONAME containing a DST and a slash, so the
# executable's DT_NEEDED entry is literally '$ORIGIN/dst/libneededslash.so'.
$(BUILD)/dst/.libs: $(BUILD)/dst/.expansions $(SRC)/libdstname.c
	LIBX=$$(sed -n 1p $(BUILD)/dst/.expansions); PLAT=$$(sed -n 2p $(BUILD)/dst/.expansions); \
	mkdir -p "$(BUILD)/dst/$$LIBX" "$(BUILD)/dst/$$PLAT" "$(BUILD)/dst/llp/$$LIBX" && \
	$(SO) -DDSTFN=dst_lib_name -DDSTVAL='"lib:'"$$LIBX"'"' -Wl,-soname,libdst_lib.so -o "$(BUILD)/dst/$$LIBX/libdst_lib.so" $(SRC)/libdstname.c && \
	$(SO) -DDSTFN=dst_plat_name -DDSTVAL='"plat:'"$$PLAT"'"' -Wl,-soname,libdst_plat.so -o "$(BUILD)/dst/$$PLAT/libdst_plat.so" $(SRC)/libdstname.c && \
	$(SO) -DDSTFN=dst_slash_name -DDSTVAL='"slash"' -Wl,-soname,'$$ORIGIN/dst/libneededslash.so' -o "$(BUILD)/dst/libneededslash.so" $(SRC)/libdstname.c && \
	$(SO) -DDSTFN=dst_llp_name -DDSTVAL='"llp"' -o "$(BUILD)/dst/llp/$$LIBX/libdst_llp.so" $(SRC)/libdstname.c && \
	ln -sf "$$LIBX/libdst_lib.so" $(BUILD)/dst/libdst_lib_linktime.so && \
	ln -sf "$$PLAT/libdst_plat.so" $(BUILD)/dst/libdst_plat_linktime.so
	touch $@
$(BUILD)/t_dst: $(SRC)/t_dst.c $(DSLIB) $(BUILD)/dst/.libs
	$(EXE) $@ $< $(BUILD)/dst/libdst_lib_linktime.so $(BUILD)/dst/libdst_plat_linktime.so $(BUILD)/dst/libneededslash.so \
	   -Wl,--no-as-needed -Wl,-rpath,'$$ORIGIN/dst/$$LIB:$$ORIGIN/dst/$$PLATFORM:$$ORIGIN' -Wl,--enable-new-dtags $(LDS)

# ---------------------------------------------------------------- rpathchain
rpathchain: $(BUILD)/rpathchain/a_dir/libA.so $(BUILD)/t_rpath_chain_rpath $(BUILD)/t_rpath_chain_runpath
$(BUILD)/rpathchain/exe_dir/libC.so: $(SRC)/libid.c Makefile
	@mkdir -p $(dir $@)
	$(call idlib,$@,C)
$(BUILD)/rpathchain/b_dir/libB.so: $(SRC)/libid.c $(BUILD)/rpathchain/exe_dir/libC.so
	@mkdir -p $(dir $@)
	$(call idlib,$@,B,-DLIBID_NEEDED_FN=libid_fn -DLIBID_CALL_DEP=libB_call_dep -L$(BUILD)/rpathchain/exe_dir -lC -Wl$(C)--no-as-needed)
$(BUILD)/rpathchain/a_dir/libA.so: $(SRC)/libid.c $(BUILD)/rpathchain/b_dir/libB.so
	@mkdir -p $(dir $@)
	$(call idlib,$@,A,-DLIBID_NEEDED_FN=libB_call_dep -L$(BUILD)/rpathchain/b_dir -lB -Wl$(C)--no-as-needed -Wl$(C)-rpath$(C)$(BUILD)/rpathchain/b_dir -Wl$(C)--enable-new-dtags -Wl$(C)-rpath-link$(C)$(BUILD)/rpathchain/exe_dir)
$(BUILD)/t_rpath_chain_rpath: $(SRC)/t_rpath_chain.c $(DSLIB) $(BUILD)/rpathchain/a_dir/libA.so
	$(EXE) $@ $< -DEXE_FLAVOR='"DT_RPATH"' -Wl,-rpath,$(BUILD)/rpathchain/exe_dir -Wl,--disable-new-dtags $(LDS)
$(BUILD)/t_rpath_chain_runpath: $(SRC)/t_rpath_chain.c $(DSLIB) $(BUILD)/rpathchain/a_dir/libA.so
	$(EXE) $@ $< -DEXE_FLAVOR='"DT_RUNPATH"' -Wl,-rpath,$(BUILD)/rpathchain/exe_dir -Wl,--enable-new-dtags $(LDS)
$(BUILD)/t_rpath_chain: $(BUILD)/t_rpath_chain_rpath
	ln -sf t_rpath_chain_rpath $@

# ---------------------------------------------------------------- filter
filter: $(BUILD)/filter/libfilter.so $(BUILD)/filter/libaux.so $(BUILD)/filter/libauxmissing.so
$(BUILD)/filter/libfiltee.so: $(SRC)/libfilter.c
	@mkdir -p $(dir $@)
	$(SO) -DFILTEE -o $@ $<
$(BUILD)/filter/libauxfiltee.so: $(SRC)/libfilter.c
	@mkdir -p $(dir $@)
	$(SO) -DAUXFILTEE -o $@ $<
$(BUILD)/filter/libfilter.so: $(SRC)/libfilter.c $(BUILD)/filter/libfiltee.so
	$(SO) -DFILTER -o $@ $< -Wl,-F,libfiltee.so
$(BUILD)/filter/libaux.so: $(SRC)/libfilter.c $(BUILD)/filter/libauxfiltee.so
	$(SO) -DAUX -o $@ $< -Wl,-f,libauxfiltee.so
$(BUILD)/filter/libauxmissing.so: $(SRC)/libfilter.c
	$(SO) -DAUX -o $@ $< -Wl,-f,libdoesnotexist_dlstress.so
$(BUILD)/t_filter: $(SRC)/t_filter.c $(DSLIB) filter
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- odd LD_LIBRARY_PATH
ODDLIBS = libodd_cwd.so libodd_cwd2.so odd/libodd_top.so odd/libodd_top2.so odd/libodd_top3.so odd/libodd_top4.so \
          odd/libodd_top5.so odd/libodd_top6.so odd/libodd_top7.so odd/libodd_top8.so \
          odd/sub/libodd_sub.so odd/sub/libodd_sub2.so odd/sub/libodd_sub3.so odd/sub/libodd_sub4.so odd/sub/libodd_sub5.so \
          odd/movable/libodd_mov.so odd/movable/libodd_mov2.so odd/movable/libodd_mov3.so
odd: $(addprefix $(BUILD)/,$(ODDLIBS)) $(BUILD)/odd/sublink
$(BUILD)/odd/sublink:
	@mkdir -p $(BUILD)/odd
	ln -sfn sub $@
$(BUILD)/libodd_%.so: $(SRC)/libid.c
	@mkdir -p $(dir $@)
	$(call idlib,$@,odd_$*)
$(BUILD)/odd/libodd_%.so: $(SRC)/libid.c
	@mkdir -p $(dir $@)
	$(call idlib,$@,odd_$*)
$(BUILD)/odd/sub/libodd_%.so: $(SRC)/libid.c
	@mkdir -p $(dir $@)
	$(call idlib,$@,odd_$*)
$(BUILD)/odd/movable/libodd_%.so: $(SRC)/libid.c
	@mkdir -p $(dir $@)
	$(call idlib,$@,odd_$*)
$(BUILD)/t_ldpath_odd: $(SRC)/t_ldpath_odd.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- odd names
oddnames: $(BUILD)/oddnames/.done
$(BUILD)/oddnames/.done: $(SRC)/libid.c Makefile
	mkdir -p $(BUILD)/oddnames/thing.so.d $(BUILD)/oddnames/dir.so
	$(call idlib,$(BUILD)/oddnames/plugin.module,plugin.module)
	$(call idlib,$(BUILD)/oddnames/noext,noext)
	$(call idlib,$(BUILD)/oddnames/libnoext,libnoext)
	$(call idlib,$(BUILD)/oddnames/.hidden.so,hidden)
	$(call idlib,$(BUILD)/oddnames/libfoo.so.1.2.3,foo123)
	$(call idlib,$(BUILD)/oddnames/libfoo.so.1.2.3.bak,foo123bak)
	$(call idlib,$(BUILD)/oddnames/thing.so.d/real.so,thing.so.d/real)
	$(call idlib,$(BUILD)/oddnames/dir.so/lib.module,dir.so/lib.module)
	$(call idlib,"$(BUILD)/oddnames/with space.so",withspace)
	$(call idlib,"$(BUILD)/oddnames/été.so",utf8)
	$(call idlib,$(BUILD)/oddnames/UPPER.SO,UPPER)
	$(call idlib,$(BUILD)/oddnames/libso,libso)
	$(call idlib,$(BUILD)/oddnames/lib.so,lib.so)
	$(call idlib,$(BUILD)/oddnames/a.so.,a.so.)
	$(call idlib,$(BUILD)/oddnames/x.py,x.py)
	$(call idlib,$(BUILD)/oddnames/x.pyc,x.pyc)
	touch $@
$(BUILD)/t_oddnames: $(SRC)/t_oddnames.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- identity
identity: $(BUILD)/identity/.done
$(BUILD)/identity/.done: $(SRC)/libid.c Makefile
	mkdir -p $(BUILD)/identity
	$(call idlib,$(BUILD)/identity/libhl1.so,hardlinked)
	ln -f $(BUILD)/identity/libhl1.so $(BUILD)/identity/libhl2.so
	$(call idlib,$(BUILD)/identity/libcopy1.so,copy)
	cp $(BUILD)/identity/libcopy1.so $(BUILD)/identity/libcopy2.so
	ln -sf libcopy2.so $(BUILD)/identity/libchain1.so
	ln -sf libchain1.so $(BUILD)/identity/libchain2.so
	ln -sf libchain2.so $(BUILD)/identity/libchain3.so
	$(call idlib,$(BUILD)/identity/libsoname_a.so,soname_a,-Wl$(C)-soname$(C)libsoname.so)
	$(call idlib,$(BUILD)/identity/libsoname_b.so,soname_b,-Wl$(C)-soname$(C)libsoname.so)
	touch $@
$(BUILD)/t_identity: $(SRC)/t_identity.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- fdopen
fdopen: $(BUILD)/fdopen/.done $(BUILD)/t_fdopen_child
$(BUILD)/fdopen/.done: $(SRC)/libid.c Makefile
	mkdir -p $(BUILD)/fdopen
	$(call idlib,$(BUILD)/fdopen/libfd_dep.so,fd_dep)
	$(call idlib,$(BUILD)/fdopen/libfd_main.so,fd_main,-DLIBID_NEEDED_FN=libid_fn -L$(BUILD)/fdopen -lfd_dep -Wl$(C)--no-as-needed -Wl$(C)-rpath$(C)'$$ORIGIN' -Wl$(C)--enable-new-dtags)
	$(call idlib,$(BUILD)/fdopen/libfd_second.so,fd_second)
	$(call idlib,$(BUILD)/fdopen/libfd_third.so,fd_third)
	$(call idlib,$(BUILD)/fdopen/libfd_fourth.so,fd_fourth)
	$(call idlib,$(BUILD)/fdopen/libfd_fifth.so,fd_fifth)
	ln -sf libfd_third.so $(BUILD)/fdopen/libfd_link.so
	touch $@
$(BUILD)/t_fdopen: $(SRC)/t_fdopen.c $(DSLIB)
	$(EXE) $@ $< $(LDS)
$(BUILD)/t_fdopen_child: $(SRC)/t_fdopen_child.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- dlmopen
dlmopen: $(BUILD)/dlmopen/.done
$(BUILD)/dlmopen/.done: $(SRC)/libns.c $(SRC)/libid.c $(SRC)/libnsdep.c Makefile
	mkdir -p $(BUILD)/dlmopen
	$(SO) -DDSTFN=ns_dep_fn -o $(BUILD)/dlmopen/libns_dep.so $(SRC)/libnsdep.c
	$(SO) -DLIBID='"ns_a"' -o $(BUILD)/dlmopen/libns_a.so $(SRC)/libns.c -L$(BUILD)/dlmopen -lns_dep -Wl,--no-as-needed -Wl,-rpath,'$$ORIGIN' -Wl,--enable-new-dtags -ldl
	$(SO) -DLIBID='"ns_b"' -o $(BUILD)/dlmopen/libns_b.so $(SRC)/libns.c -L$(BUILD)/dlmopen -lns_dep -Wl,--no-as-needed -Wl,-rpath,'$$ORIGIN' -Wl,--enable-new-dtags -ldl
	$(call idlib,$(BUILD)/dlmopen/libns_more.so,ns_more)
	$(call idlib,$(BUILD)/dlmopen/libns_broken.so,ns_broken,-L$(BUILD)/dlmopen -l:libns_gone.so -Wl$(C)--no-as-needed)
	rm -f $(BUILD)/dlmopen/libns_gone.so
	touch $@
# libns_gone.so must exist at link time and be gone at run time
$(BUILD)/dlmopen/libns_gone.so: $(SRC)/libid.c
	@mkdir -p $(dir $@)
	$(call idlib,$@,gone)
$(BUILD)/dlmopen/.done: $(BUILD)/dlmopen/libns_gone.so
$(BUILD)/t_dlmopen: $(SRC)/t_dlmopen.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- odd ELF
oddelf: $(BUILD)/oddelf/.done
$(BUILD)/oddelf/.done: $(SRC)/libid.c $(SRC)/libbigbss.c $(SRC)/libtextrel.c Makefile
	mkdir -p $(BUILD)/oddelf
	$(call idlib,$(BUILD)/oddelf/libelf_plain.so,nosect)
ifeq ($(HAVE_STRIP_SH),1)
	objcopy --strip-section-headers $(BUILD)/oddelf/libelf_plain.so $(BUILD)/oddelf/libelf_nosect.so
else
	cp $(BUILD)/oddelf/libelf_plain.so $(BUILD)/oddelf/libelf_nosect.so
endif
	$(call idlib,$(BUILD)/oddelf/libelf_align2m.so,align2m,-Wl$(C)-z$(C)max-page-size=0x200000 -Wl$(C)-z$(C)separate-code)
	$(SO) -I$(SRC) -o $(BUILD)/oddelf/libelf_bigbss.so $(SRC)/libbigbss.c
	$(call idlib,$(BUILD)/oddelf/libelf_sparse.so,sparse)
	truncate -s +64M $(BUILD)/oddelf/libelf_sparse.so
	$(call idlib,$(BUILD)/oddelf/libelf_trail.so,trail)
	head -c 1048576 /dev/urandom >> $(BUILD)/oddelf/libelf_trail.so
	$(call idlib,$(BUILD)/oddelf/libelf_tiny.so,tiny,-s -Wl$(C)--build-id=none -fno-asynchronous-unwind-tables)
	$(call idlib,$(BUILD)/oddelf/libelf_noexec.so,noexec,-Wl$(C)-z$(C)noexecstack)
	$(call idlib,$(BUILD)/oddelf/libelf_relro.so,relro,-Wl$(C)-z$(C)relro$(C)-z$(C)now)
	$(CC) $(TESTCF) -shared -fno-pic -mcmodel=large -o $(BUILD)/oddelf/libelf_textrel.so $(SRC)/libtextrel.c -Wl,-z,notext 2>/dev/null || \
	   $(call idlib,$(BUILD)/oddelf/libelf_textrel.so,textrel-fallback)
	touch $@
$(BUILD)/t_oddelf: $(SRC)/t_oddelf.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- dlflags
dlflags: $(BUILD)/dlflags/.done
$(BUILD)/dlflags/.done: $(SRC)/libid.c $(SRC)/libflags_misc.c Makefile
	mkdir -p $(BUILD)/dlflags
	$(call idlib,$(BUILD)/dlflags/libfl_noopen.so,noopen,-Wl$(C)-z$(C)nodlopen)
	$(call idlib,$(BUILD)/dlflags/libfl_nodlopen_dep.so,needs_noopen,-DLIBID_NEEDED_FN=libid_fn -L$(BUILD)/dlflags -lfl_noopen -Wl$(C)--no-as-needed -Wl$(C)-rpath$(C)'$$ORIGIN')
	$(call idlib,$(BUILD)/dlflags/libfl_nodelete.so,nodelete,-Wl$(C)-z$(C)nodelete)
	$(call idlib,$(BUILD)/dlflags/libfl_plain.so,plain)
	$(SO) -DFL_INTERPOSE -o $(BUILD)/dlflags/libfl_interpose.so $(SRC)/libflags_misc.c -Wl,-z,interpose
	$(SO) -DFL_VICTIM -o $(BUILD)/dlflags/libfl_victim.so $(SRC)/libflags_misc.c
	$(call idlib,$(BUILD)/dlflags/libfl_initfirst.so,initfirst,-Wl$(C)-z$(C)initfirst)
	$(call idlib,$(BUILD)/dlflags/libfl_execstack.so,execstack,-Wl$(C)-z$(C)execstack)
	$(SO) -DFL_DEEPBIND -o $(BUILD)/dlflags/libfl_deepbind.so $(SRC)/libflags_misc.c
	cp $(BUILD)/dlflags/libfl_deepbind.so $(BUILD)/dlflags/libfl_deepbind2.so
	$(SO) -DFL_GLOBAL -o $(BUILD)/dlflags/libfl_global.so $(SRC)/libflags_misc.c
	touch $@
$(BUILD)/t_dlflags: $(SRC)/t_dlflags.c $(DSLIB)
	$(EXE) $@ $< -rdynamic $(LDS)

# ---------------------------------------------------------------- ctor introspection
ctor: $(BUILD)/ctor/.done
$(BUILD)/ctor/.done: $(SRC)/libci.c $(SRC)/libid.c Makefile
	mkdir -p $(BUILD)/ctor
	$(call idlib,$(BUILD)/ctor/libci_inner.so,ci_inner)
	$(call idlib,$(BUILD)/ctor/libci_late.so,ci_late)
	$(SO) -DCI_CTOR -o $(BUILD)/ctor/libci_ctor.so $(SRC)/libci.c -Wl,-rpath,'$$ORIGIN' -ldl
	$(SO) -DCI_IFUNC -o $(BUILD)/ctor/libci_ifunc.so $(SRC)/libci.c -ldl
	$(SO) -DCI_IFUNC2 -o $(BUILD)/ctor/libci_ifunc2.so $(SRC)/libci.c -ldl
	$(SO) -DCI_IFUNC3 -o $(BUILD)/ctor/libci_ifunc3.so $(SRC)/libci.c -ldl
	$(SO) -DCI_DTOR -o $(BUILD)/ctor/libci_dtor.so $(SRC)/libci.c -Wl,-rpath,'$$ORIGIN' -ldl
	$(SO) -DCI_TLSINIT -o $(BUILD)/ctor/libci_tlsinit.so $(SRC)/libci.c
	touch $@
$(BUILD)/t_ctor_introspect: $(SRC)/t_ctor_introspect.c $(DSLIB) ctor
	$(EXE) $@ $< -L$(BUILD)/ctor -lci_ifunc -Wl,--no-as-needed -Wl,-rpath,$(BUILD)/ctor $(LDS)

# ---------------------------------------------------------------- dlerror
dlerror: $(BUILD)/dlerror/.done
$(BUILD)/dlerror/.done: $(SRC)/libid.c $(SRC)/libbroken.c $(SRC)/trampoline.c $(SRC)/badalign.py $(SRC)/ver.map Makefile
	chmod -R u+rwx $(BUILD)/dlerror 2>/dev/null; mkdir -p $(BUILD)/dlerror/dir0111 $(BUILD)/dlerror/dir0000 $(BUILD)/dlerror/libdir.so
	$(call idlib,$(BUILD)/dlerror/libok.so,ok)
	$(call idlib,$(BUILD)/dlerror/libperm0000.so,perm0000); chmod 0000 $(BUILD)/dlerror/libperm0000.so
	$(call idlib,$(BUILD)/dlerror/libperm0111.so,perm0111); chmod 0111 $(BUILD)/dlerror/libperm0111.so
	$(call idlib,$(BUILD)/dlerror/libperm0444.so,perm0444); chmod 0444 $(BUILD)/dlerror/libperm0444.so
	$(call idlib,$(BUILD)/dlerror/dir0111/libok.so,ok_in_0111); chmod 0111 $(BUILD)/dlerror/dir0111
	$(call idlib,$(BUILD)/dlerror/dir0000/libok.so,ok_in_0000); chmod 0000 $(BUILD)/dlerror/dir0000
	echo "this is not an ELF file" > $(BUILD)/dlerror/libtext.so
	: > $(BUILD)/dlerror/libempty.so
	head -c 64 $(BUILD)/dlerror/libok.so > $(BUILD)/dlerror/libtrunc64.so
	head -c 512 $(BUILD)/dlerror/libok.so > $(BUILD)/dlerror/libtrunchalf.so
ifeq ($(HAVE_M32),1)
	$(CC) -m32 -shared -fPIC -o $(BUILD)/dlerror/libclass32.so $(SRC)/libid.c -DLIBID='"class32"'
else
	cp $(BUILD)/dlerror/libok.so $(BUILD)/dlerror/libclass32.so; printf '\001' | dd of=$(BUILD)/dlerror/libclass32.so bs=1 seek=4 conv=notrunc 2>/dev/null
endif
	cp $(BUILD)/dlerror/libok.so $(BUILD)/dlerror/libmachine.so; printf '\027\000' | dd of=$(BUILD)/dlerror/libmachine.so bs=1 seek=18 conv=notrunc 2>/dev/null
	$(PYTHON) $(SRC)/badalign.py $(BUILD)/dlerror/libok.so $(BUILD)/dlerror/libbadalign.so
	$(call idlib,$(BUILD)/dlerror/libgone.so,gone)
	$(call idlib,$(BUILD)/dlerror/libmissingdep.so,missingdep,-L$(BUILD)/dlerror -lgone -Wl$(C)--no-as-needed)
	$(call idlib,$(BUILD)/dlerror/libmissingorigin.so,missingorigin,-L$(BUILD)/dlerror -lgone -Wl$(C)--no-as-needed -Wl$(C)-rpath$(C)'$$ORIGIN/nowhere')
	rm -f $(BUILD)/dlerror/libgone.so
	$(SO) -DBROKEN_UNDEF -o $(BUILD)/dlerror/libundef.so $(SRC)/libbroken.c
	$(SO) -DBROKEN_UNDEFDATA -o $(BUILD)/dlerror/libundefdata.so $(SRC)/libbroken.c
	$(SO) -DBROKEN_VERPROVIDER -o $(BUILD)/dlerror/libverprov.so $(SRC)/libbroken.c -Wl,--version-script,$(SRC)/ver.map -Wl,-soname,libverprov.so
	$(SO) -DBROKEN_VERUSER -o $(BUILD)/dlerror/libneedver.so $(SRC)/libbroken.c -L$(BUILD)/dlerror -lverprov -Wl,--no-as-needed -Wl,-rpath,'$$ORIGIN'
	$(SO) -DBROKEN_VERPROVIDER -o $(BUILD)/dlerror/libverprov.so $(SRC)/libbroken.c -Wl,--version-script,$(SRC)/ver_old.map -Wl,-soname,libverprov.so
	$(call idlib,$(BUILD)/dlerror/libnoopen.so,noopen,-Wl$(C)-z$(C)nodlopen)
	$(EXE) $(BUILD)/dlerror/exe_pie $(SRC)/trampoline.c -fPIE -pie
	$(EXE) $(BUILD)/dlerror/exe_nopie $(SRC)/trampoline.c -no-pie
	$(EXE) $(BUILD)/dlerror/exe_static $(SRC)/trampoline.c -static
	ln -sf loop2.so $(BUILD)/dlerror/loop1.so; ln -sf loop1.so $(BUILD)/dlerror/loop2.so
	ln -sf does_not_exist.so $(BUILD)/dlerror/dangling.so
	touch $@
$(BUILD)/t_dlerror: $(SRC)/t_dlerror.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- reexec
reexec: $(BUILD)/t_reexec $(BUILD)/t_reexec_argc0 $(BUILD)/reexec/.done
$(BUILD)/reexec/libreexec_dep.so: $(SRC)/libid.c
	@mkdir -p $(dir $@)
	$(call idlib,$@,reexec_dep)
$(BUILD)/t_reexec: $(SRC)/t_reexec.c $(DSLIB) $(BUILD)/reexec/libreexec_dep.so
	$(EXE) $@ $< -L$(BUILD)/reexec -lreexec_dep -Wl,--no-as-needed -Wl,-rpath,'$$ORIGIN/reexec:$$ORIGIN' -Wl,--enable-new-dtags $(LDS)
$(BUILD)/t_reexec_argc0: $(SRC)/t_reexec_argc0.c $(DSLIB)
	$(EXE) $@ $< $(LDS)
$(BUILD)/reexec/.done: $(BUILD)/t_reexec $(SRC)/trampoline.c $(SRC)/soexe.c $(SRC)/libid.c $(SRC)/libmisc.c Makefile
	mkdir -p $(BUILD)/reexec/altlib $(BUILD)/reexec/interp
	ln -sf ../t_reexec $(BUILD)/reexec/t_reexec_link
	ln -f $(BUILD)/t_reexec $(BUILD)/reexec/t_reexec_hard
	cp $(BUILD)/t_reexec $(BUILD)/reexec/t_reexec_0111; chmod 0111 $(BUILD)/reexec/t_reexec_0111
	printf '#!%s --child shebang-self\n' $(BUILD)/t_reexec > $(BUILD)/reexec/reexec.script; chmod +x $(BUILD)/reexec/reexec.script
	printf '#!/usr/bin/env -S %s --child shebang-env\n' $(BUILD)/t_reexec > $(BUILD)/reexec/reexec_env.script; chmod +x $(BUILD)/reexec/reexec_env.script
	$(call idlib,$(BUILD)/reexec/libreexec_preload.so,preload)
	$(call idlib,$(BUILD)/reexec/altlib/libreexec_dep.so,reexec_dep_ALT)
	$(SO) -o $(BUILD)/reexec/libsoexe.so $(SRC)/soexe.c -Wl,-e,soexe_entry
	$(EXE) $(BUILD)/reexec/t_static_trampoline $(SRC)/trampoline.c -static
	$(EXE) $(BUILD)/reexec/t_staticpie_trampoline $(SRC)/trampoline.c -static-pie || cp $(BUILD)/reexec/t_static_trampoline $(BUILD)/reexec/t_staticpie_trampoline
	ln -sf $(LDSO) $(BUILD)/reexec/interp/ld-link.so
	cp $(LDSO) $(BUILD)/reexec/interp/ld-copy.so
	$(EXE) $(BUILD)/reexec/t_reexec_altinterp $(SRC)/t_reexec.c $(DEFS) -L$(BUILD)/reexec -lreexec_dep -Wl,--no-as-needed -Wl,-rpath,$(BUILD)/reexec -Wl,--enable-new-dtags -Wl,--dynamic-linker,$(BUILD)/reexec/interp/ld-link.so $(LDS)
	$(EXE) $(BUILD)/reexec/t_reexec_copyinterp $(SRC)/t_reexec.c $(DEFS) -L$(BUILD)/reexec -lreexec_dep -Wl,--no-as-needed -Wl,-rpath,$(BUILD)/reexec -Wl,--enable-new-dtags -Wl,--dynamic-linker,$(BUILD)/reexec/interp/ld-copy.so $(LDS)
	$(EXE) $(BUILD)/reexec/t_reexec_relinterp $(SRC)/t_reexec.c $(DEFS) -L$(BUILD)/reexec -lreexec_dep -Wl,--no-as-needed -Wl,-rpath,$(BUILD)/reexec -Wl,--enable-new-dtags -Wl,--dynamic-linker,interp/ld-link.so $(LDS)
	touch $@

# ---------------------------------------------------------------- fileid
fileid: $(BUILD)/fileid/.done
$(BUILD)/fileid/.done: $(SRC)/libid.c Makefile
	mkdir -p $(BUILD)/fileid
	$(call idlib,$(BUILD)/fileid/libfileid_a.so,fileid_a)
	$(call idlib,$(BUILD)/fileid/libfileid_b.so,fileid_b)
	ln -sf libfileid_b.so $(BUILD)/fileid/libfileid_link.so
	touch $@
$(BUILD)/t_fileid: $(SRC)/t_fileid.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- procstate
PSLIBS = base cd cd2 umask sigchld blocked t0 t1 t2 t3 t4 t5 t6 t7 sig deep nofile nofile2 closed sweep closerange closefrom dup2 child forkchild
procstate: $(BUILD)/procstate/.done $(BUILD)/t_procstate_child
$(BUILD)/procstate/.done: $(SRC)/libid.c $(SRC)/libforkctor.c Makefile
	mkdir -p $(BUILD)/procstate/hidden
	for n in $(PSLIBS); do $(call idlib,$(BUILD)/procstate/libps_$$n.so,ps_$$n) || exit 1; done
	$(call idlib,$(BUILD)/procstate/hidden/libps_hidden.so,ps_hidden)
	$(SO) -o $(BUILD)/procstate/libps_forkctor.so $(SRC)/libforkctor.c -ldl
	touch $@
$(BUILD)/t_procstate: $(SRC)/t_procstate.c $(DSLIB)
	$(EXE) $@ $< $(LDS)
$(BUILD)/t_procstate_child: $(SRC)/t_procstate_child.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- realpath
realpath: $(BUILD)/realpath/.done
$(BUILD)/realpath/.done: $(SRC)/libid.c Makefile
	mkdir -p $(BUILD)/realpath/other
	$(call idlib,$(BUILD)/realpath/libreal.so,real)
	ln -sf libreal.so $(BUILD)/realpath/chain1.so
	for i in $$(seq 2 41); do ln -sf chain$$((i-1)).so $(BUILD)/realpath/chain$$i.so; done
	ln -sf loop_b.so $(BUILD)/realpath/loop_a.so; ln -sf loop_a.so $(BUILD)/realpath/loop_b.so
	ln -sfn . $(BUILD)/realpath/dirlink
	ln -sf libreal.so $(BUILD)/realpath/rel_link.so
	cp $(BUILD)/realpath/libreal.so $(BUILD)/realpath/other/libother.so
	ln -sf $(BUILD)/realpath/other/libother.so $(BUILD)/realpath/abs_link.so
	ln -sf ../realpath/spindle.0123456789abcdef/../libreal.so $(BUILD)/realpath/spindlelike.so
	mkdir -p $(BUILD)/realpath/spindle.0123456789abcdef
	ln -sf nothing_here.so $(BUILD)/realpath/dangling.so
	touch $@
$(BUILD)/t_realpath: $(SRC)/t_realpath.c $(DSLIB)
	$(EXE) $@ $< $(LDS)

# ---------------------------------------------------------------- misc exe
miscexe: $(BUILD)/miscexe/.done
$(BUILD)/miscexe/.done: $(SRC)/libmisc.c $(BUILD)/t_misc_exe Makefile
	mkdir -p $(BUILD)/miscexe/stub
	$(SO) -DMISC_EXESTUB -Wl,-soname,t_misc_exe -o $(BUILD)/miscexe/stub/t_misc_exe.so $(SRC)/libmisc.c
	$(SO) -DMISC_NEEDSEXE -o $(BUILD)/miscexe/libneedsexe.so $(SRC)/libmisc.c -L$(BUILD)/miscexe/stub -l:t_misc_exe.so -Wl,--no-as-needed
	$(SO) -DMISC_PRELOAD -o $(BUILD)/miscexe/libmisc_preload.so $(SRC)/libmisc.c -ldl
	for i in $$(seq 0 39); do $(SO) -DMISC_IETLS -o $(BUILD)/miscexe/libietls$$i.so $(SRC)/libmisc.c || exit 1; done
	touch $@
$(BUILD)/t_misc_exe: $(SRC)/t_misc_exe.c $(DSLIB)
	$(EXE) $@ $< -rdynamic -Wl,-soname,t_misc_exe -Wl,-rpath,'$$ORIGIN' -Wl,--enable-new-dtags $(LDS)

# ---------------------------------------------------------------- python
python: $(BUILD)/python/.done
$(BUILD)/python/.done: $(SRC)/libid.c $(SRC)/t_python.py $(SRC)/pyfiles.sh $(SRC)/pyext.c Makefile
	mkdir -p $(BUILD)/python
	$(call idlib,$(BUILD)/python/libpy_a.so,py_a)
	$(call idlib,$(BUILD)/python/libpy_b.so,py_b)
	$(call idlib,$(BUILD)/python/libpy_c.so,py_c)
	$(call idlib,$(BUILD)/python/libpy_d.so,py_d)
	$(call idlib,$(BUILD)/python/libpy_0111.so,py_0111); chmod 0111 $(BUILD)/python/libpy_0111.so
	cp $(BUILD)/python/libpy_a.so $(BUILD)/python/libpy_copy.so
	ln -sf libpy_a.so $(BUILD)/python/link_to_a.so
	echo "not elf" > $(BUILD)/python/text.so
	cp $(SRC)/t_python.py $(BUILD)/t_python.py
	PYTHON=$(PYTHON) sh $(SRC)/pyfiles.sh $(BUILD)/python
ifneq ($(PY_INC),)
	mkdir -p $(BUILD)/python/extmod
	$(SO) -I$(PY_INC) -o $(BUILD)/python/extmod/dlstress_ext$(PY_EXT) $(SRC)/pyext.c -ldl
endif
	touch $@

# ---------------------------------------------------------------- libc-like names
# $(call libcname, exe-suffix, libdir-relative, libfile, variant-string)
define libcname
$(BUILD)/t_libcname_$(1): $(SRC)/t_libcname.c $(SRC)/libid.c $(DSLIB) Makefile
	mkdir -p $(BUILD)/libcname/$(2)
	$(call idlib,$(BUILD)/libcname/$(2)/$(3),libcname_$(1))
	$(EXE) $$@ $$< -DVARIANT='"$(4)"' $(BUILD)/libcname/$(2)/$(3) -Wl,--no-as-needed -Wl,-rpath,$(BUILD)/libcname/$(2) $(LDS)
endef
$(eval $(call libcname,dir,glibc-hwcaps/x86-64-v3,libfoo.so,dir glibc-hwcaps/))
$(eval $(call libcname,dir2,my-libc-build,libfoo.so,dir my-libc-build/))
$(eval $(call libcname,dir3,proj.libc.tests,libfoo.so,dir proj.libc.tests/))
$(eval $(call libcname,file,plain,libc.helper.so,file libc.helper.so))
$(eval $(call libcname,file2,plain,libc-shim.so,file libc-shim.so))
$(eval $(call libcname,dl,libdl-wrappers,libfoo.so,dir libdl-wrappers/))
libcname: $(BUILD)/t_libcname_dir $(BUILD)/t_libcname_dir2 $(BUILD)/t_libcname_dir3 $(BUILD)/t_libcname_file $(BUILD)/t_libcname_file2 $(BUILD)/t_libcname_dl

# ---------------------------------------------------------------- stock tools
# nothing to build; the runner uses libleakcheck.so via LD_PRELOAD
stock:

clean:
	chmod -R u+rwx $(BUILD) 2>/dev/null; rm -rf $(BUILD)

.PHONY: all check dirs clean libcname hwcaps dst rpathchain filter odd oddnames identity fdopen dlmopen oddelf dlflags ctor dlerror reexec fileid procstate realpath miscexe python stock
