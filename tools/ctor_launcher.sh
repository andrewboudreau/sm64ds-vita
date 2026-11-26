#!/bin/sh
# Compiler launcher for the decomp TUs (cmake/game.cmake): compiles, then renames the object's
# .init_array to port_ctors_<module>, the DS module whose start runs those static initializers
# (tools/gen_modmap.py explains why).
#
#   ctor_launcher.sh <objcopy> <modmap.txt> <compiler> <args...>
objcopy=$1
modmap=$2
shift 2
"$@" || exit $?

out=
src=
prev=
for arg in "$@"; do
    case $prev in
    -o) out=$arg ;;
    -c) src=$arg ;;
    esac
    prev=$arg
done
[ -n "$out" ] && [ -n "$src" ] || exit 0

rel=${src#*/portified/}
module=$(grep -F -m1 "$rel " "$modmap" | cut -d' ' -f2)
[ -n "$module" ] || module=main
exec "$objcopy" --rename-section .init_array=port_ctors_"$module",alloc,load,data,contents "$out"
