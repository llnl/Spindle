#!/usr/bin/env python3
"""Python-side loading oddities.  Run with cwd = BUILDDIR, python3 -I.

- ctypes.CDLL by relative path, after os.chdir, by bare name with
  LD_LIBRARY_PATH, via ctypes.util.find_library (shells out to ldconfig/gcc)
- importing an extension module (.so built from a C file; no Python headers
  needed because we use a hand-written PyInit via ctypes? no -- we instead
  build a minimal extension with the stable ABI symbols stubbed) is skipped
  when Python.h is unavailable; the Makefile sets HAVE_PYTHON_H.
- importing a pure-python package through a symlinked directory, a .pyc-only
  directory (sources removed), a zip file on sys.path, and a namespace
  package split across two dirs
- __file__ / __spec__.origin / inspect.getsourcefile for each
- os.path.realpath / os.readlink / os.stat consistency on the loaded .so
- sys.executable, sys.argv[0], os.readlink('/proc/self/exe')
- multiprocessing with the 'spawn' start method (re-execs the interpreter)
- subprocess of ourselves through a shebang script
- os.execv of sys.executable with -I and a -c that reports identity
"""
import ctypes, ctypes.util, os, sys, importlib, importlib.util, zipimport, subprocess

BUILD = os.getcwd()
CACHE_HINTS = ("spindlens-dso", "/spindle.")

def iscache(s):
    return s is not None and any(h in str(s) for h in CACHE_HINTS)

def p(label, value):
    v = str(value)
    if v.startswith(BUILD + "/"):
        v = v[len(BUILD) + 1:]
    print(f"{label}: {v}{'   <-- CACHE' if iscache(value) else ''}")

def main():
    p("sys.executable", sys.executable)
    p("argv0", sys.argv[0])
    p("/proc/self/exe", os.readlink("/proc/self/exe"))
    p("comm", open("/proc/self/comm").read().strip())

    # ctypes
    lib = ctypes.CDLL("python/libpy_a.so")
    p("CDLL relative name", lib._name)
    f = lib.libid_self_lname; f.restype = ctypes.c_char_p
    p("CDLL relative self l_name", f().decode())
    os.chdir("python")
    lib2 = ctypes.CDLL("./libpy_b.so")
    f = lib2.libid_self_lname; f.restype = ctypes.c_char_p
    p("CDLL ./ after chdir self l_name", f().decode())
    os.chdir(BUILD)
    lib3 = ctypes.CDLL("libpy_c.so")    # bare, LD_LIBRARY_PATH=python set by runner
    f = lib3.libid_self_lname; f.restype = ctypes.c_char_p
    p("CDLL bare self l_name", f().decode())
    fl = ctypes.util.find_library("py_c")
    p("find_library('py_c')", fl)
    fz = ctypes.util.find_library("z")
    p("find_library('z')", fz)
    if fz:
        z = ctypes.CDLL(fz)
        p("CDLL(z) _name", z._name)
    # PyDLL / mode flags
    lib4 = ctypes.CDLL("python/libpy_d.so", mode=ctypes.RTLD_GLOBAL)
    p("CDLL RTLD_GLOBAL", lib4._name)
    try:
        ctypes.CDLL("python/nope.so")
    except OSError as e:
        p("CDLL missing error", e)
    try:
        ctypes.CDLL("python/libpy_0111.so")
    except OSError as e:
        p("CDLL mode 0111 error", e)
    try:
        ctypes.CDLL("python/text.so")
    except OSError as e:
        p("CDLL text file error", e)

    # stat consistency on a loaded lib
    path = os.path.join(BUILD, "python/libpy_a.so")
    st = os.stat(path)
    with open(path, "rb") as fh:
        fst = os.fstat(fh.fileno())
        head = fh.read(4)
    p("stat vs fstat ino", "same" if st.st_ino == fst.st_ino else "different")
    p("stat vs fstat size", "same" if st.st_size == fst.st_size else "different")
    p("elf header", head == b"\x7fELF")
    p("realpath", os.path.realpath("python/../python/./libpy_a.so"))
    p("realpath via link", os.path.realpath("python/link_to_a.so"))
    p("readlink", os.readlink("python/link_to_a.so"))
    p("samefile(link, a)", os.path.samefile("python/link_to_a.so", "python/libpy_a.so"))
    p("samefile(a, copy)", os.path.samefile("python/libpy_copy.so", "python/libpy_a.so"))
    p("samestat(stat, lstat of link)", os.path.samestat(os.stat("python/link_to_a.so"), os.lstat("python/link_to_a.so")))

    # pure python imports through odd paths
    sys.path[:0] = [os.path.join(BUILD, "python/pkgs_link"),       # symlink -> pkgs
                    os.path.join(BUILD, "python/pyconly"),         # only __pycache__-less .pyc
                    os.path.join(BUILD, "python/pkgs.zip"),
                    os.path.join(BUILD, "python/ns1"), os.path.join(BUILD, "python/ns2")]
    import pkga
    p("pkga.__file__", pkga.__file__)
    p("pkga origin", pkga.__spec__.origin)
    p("pkga value", pkga.VALUE)
    import pyconlymod
    p("pyconlymod.__file__", pyconlymod.__file__)
    p("pyconlymod value", pyconlymod.VALUE)
    import zipmod
    p("zipmod.__file__", zipmod.__file__)
    p("zipmod loader", type(zipmod.__loader__).__name__)
    import nspkg.one, nspkg.two
    p("nspkg path count", len(list(nspkg.__path__)))
    p("nspkg.one", nspkg.one.VALUE); p("nspkg.two", nspkg.two.VALUE)
    # bytecode cache written next to a relocated .py?
    import pkga.sub
    p("pkga.sub cached", os.path.basename(pkga.sub.__cached__ or "none"))
    p("pkga.sub cache exists", os.path.exists(pkga.sub.__cached__) if pkga.sub.__cached__ else None)
    # importlib from an explicit file path and from a path with ".."
    spec = importlib.util.spec_from_file_location("direct", os.path.join(BUILD, "python/pkgs/../pkgs/direct.py"))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    p("direct.__file__", m.__file__); p("direct value", m.VALUE)

    # extension module, if built
    if os.path.exists(os.path.join(BUILD, "python/extmod")):
        sys.path.insert(0, os.path.join(BUILD, "python/extmod"))
        try:
            import dlstress_ext
            p("ext __file__", dlstress_ext.__file__)
            p("ext self", dlstress_ext.self_path())
        except Exception as e:
            p("ext import error", e)

    # re-exec the interpreter in a few ways
    code = ("import os,sys;print('child exe', os.readlink('/proc/self/exe'));"
            "print('child argv0', sys.argv[0]);print('child comm', open('/proc/self/comm').read().strip())")
    r = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True)
    print(r.stdout, end="")
    r = subprocess.run([os.path.join(BUILD, "python/shebang.py"), "x"], capture_output=True, text=True)
    print(r.stdout, end=""); print("shebang rc", r.returncode, r.stderr.strip()[:200])
    r = subprocess.run(["env", "python3", "-I", "-c", code], capture_output=True, text=True)
    print(r.stdout, end="")
    import multiprocessing as mp
    ctx = mp.get_context("spawn")
    q = ctx.Queue()
    pr = ctx.Process(target=_spawn_child, args=(q,)); pr.start()
    print(q.get()); pr.join()
    print("spawn rc", pr.exitcode)
    sys.stdout.flush()
    os.execv(sys.executable, [sys.executable, "-I", "-c", code])

def _spawn_child(q):
    q.put("spawn child exe %s comm %s" % (os.readlink("/proc/self/exe"), open("/proc/self/comm").read().strip()))

if __name__ == "__main__":
    main()
