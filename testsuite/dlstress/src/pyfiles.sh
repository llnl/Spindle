#!/bin/sh
# Create the pure-python fixtures for t_python.py under $1
set -e
D="$1"
mkdir -p "$D/pkgs/pkga" "$D/pyconly" "$D/ns1/nspkg" "$D/ns2/nspkg" "$D/ziptmp"
echo 'VALUE = "pkga"' > "$D/pkgs/pkga/__init__.py"
echo 'VALUE = "sub"' > "$D/pkgs/pkga/sub.py"
echo 'VALUE = "direct"' > "$D/pkgs/direct.py"
ln -sfn pkgs "$D/pkgs_link"
echo 'VALUE = "pyconly"' > "$D/pyconly/pyconlymod.py"
${PYTHON:-python3} -c "import py_compile,sys; py_compile.compile(sys.argv[1], cfile=sys.argv[2], doraise=True)" "$D/pyconly/pyconlymod.py" "$D/pyconly/pyconlymod.pyc"
rm "$D/pyconly/pyconlymod.py"
echo 'VALUE = "zip"' > "$D/ziptmp/zipmod.py"
(cd "$D/ziptmp" && rm -f ../pkgs.zip && ${PYTHON:-python3} -m zipfile -c ../pkgs.zip zipmod.py)
echo 'VALUE = "one"' > "$D/ns1/nspkg/one.py"
echo 'VALUE = "two"' > "$D/ns2/nspkg/two.py"
cat > "$D/shebang.py" <<PY
#!/usr/bin/env python3
import os, sys
print("shebang child exe", os.readlink("/proc/self/exe"))
print("shebang child argv0", sys.argv[0])
print("shebang child comm", open("/proc/self/comm").read().strip())
PY
chmod +x "$D/shebang.py"
