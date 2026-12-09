/* Minimal CPython extension module reporting its own path via dladdr. */
#define _GNU_SOURCE
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <dlfcn.h>
static PyObject *self_path(PyObject *self, PyObject *args)
{
   Dl_info info;
   (void) self; (void) args;
   if (dladdr((void *) self_path, &info) && info.dli_fname)
      return PyUnicode_FromString(info.dli_fname);
   Py_RETURN_NONE;
}
static PyMethodDef methods[] = { { "self_path", self_path, METH_NOARGS, NULL }, { NULL, NULL, 0, NULL } };
static struct PyModuleDef mod = { PyModuleDef_HEAD_INIT, "dlstress_ext", NULL, -1, methods };
PyMODINIT_FUNC PyInit_dlstress_ext(void) { return PyModule_Create(&mod); }
