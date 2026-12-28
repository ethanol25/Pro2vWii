#!/bin/bash
set -e
W=${1:-$(dirname "$0")/../build/gcc411}
JOBS=${JOBS:-$(nproc)}
SUM=f1f116d3f6281ffe961b68255bdc446cd164d7b9d159cb302236a6175d215a51
mkdir -p "$W/obj" "$W/logs"
cd "$W"; W=$PWD

[ -f gcc.tar.bz2 ] || { curl -sSfL -o gcc.tar.bz2.part https://ftp.gnu.org/gnu/gcc/gcc-4.1.1/gcc-core-4.1.1.tar.bz2; mv gcc.tar.bz2.part gcc.tar.bz2; }
echo "$SUM  gcc.tar.bz2" | sha256sum -c -
[ -d gcc-4.1.1 ] || tar xjf gcc.tar.bz2
cd obj

HOST=i686-pc-linux-gnu; M=-m32
if [ "${M32:-1}" = 0 ]; then HOST=x86_64-pc-linux-gnu; M=-m64; fi
F="-O2 -std=gnu89 -fgnu89-inline -fcommon -fpermissive -w -fno-strict-aliasing"

step() {
    local log="../logs/$1.log"; shift
    "$@" > "$log" 2>&1 || { tail -n 30 "$log"; echo "failed, log in $W/logs"; exit 1; }
}
[ -f Makefile ] || step configure env MAKEINFO=true CC="${CC:-gcc} $M" CFLAGS="$F" ../gcc-4.1.1/configure \
    --build=$HOST --host=$HOST --target=arm-elf --enable-languages=c --disable-nls --disable-shared --disable-threads \
    --disable-libssp --without-headers --with-newlib --with-cpu=arm926ej-s --disable-werror
step libs make -j"$JOBS" MAKEINFO=true CFLAGS="$F" configure-gcc all-libiberty all-libcpp all-build-libiberty
step gcc make -C gcc -j"$JOBS" MAKEINFO=true CFLAGS="$F" cc1 xgcc
echo "done: $W/obj/gcc/xgcc"
