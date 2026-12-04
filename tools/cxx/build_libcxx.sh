#!/bin/bash
# Builds LLVM libc++/libc++abi/libunwind (static, musl i386) into $NEX_CXX_ROOT. Needs clang, cmake, ninja, gcc-multilib and /opt/musl32 (scripts/setup-musl32.sh).
# Source: llvm-project 18.1.x (extract libcxx libcxxabi libunwind runtimes cmake llvm/cmake llvm/utils/llvm-lit third-party) into $LLVM_SRC.
set -e
S=${LLVM_SRC:-$HOME/llvm-project}; B=${CXX_BUILD:-/tmp/nex-cxx-build}; R=${NEX_CXX_ROOT:-$HOME/nex-cxx-sdk}
rm -rf $B; mkdir -p $B $R
FL="--target=i386-unknown-linux-musl -m32 -march=i586 -mno-sse -mno-mmx -fno-pie -fno-stack-protector -nostdinc -isystem $(clang -print-resource-dir)/include -isystem /opt/musl32/include -idirafter /opt/musl32/kinc -O2"
cmake -S $S/runtimes -B $B -G Ninja \
 -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$R \
 -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_ASM_COMPILER=clang \
 -DCMAKE_C_FLAGS="$FL" -DCMAKE_CXX_FLAGS="$FL" -DCMAKE_ASM_FLAGS="$FL" \
 -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=i386 \
 -DLLVM_ENABLE_RUNTIMES="libunwind;libcxxabi;libcxx" -DLLVM_INCLUDE_TESTS=OFF -DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=OFF \
 -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBUNWIND_ENABLE_SHARED=OFF \
 -DLIBCXX_HAS_MUSL_LIBC=ON -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF -DLIBUNWIND_INCLUDE_TESTS=OFF \
 -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXXABI_ENABLE_STATIC_UNWINDER=ON \
 -DLIBCXX_USE_COMPILER_RT=OFF -DLIBCXXABI_USE_COMPILER_RT=OFF -DLIBUNWIND_USE_COMPILER_RT=OFF \
 -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_INCLUDE_DOCS=OFF -DLIBCXXABI_INCLUDE_DOCS=OFF
echo CONFIGURED
ninja -C $B cxx cxxabi unwind
ninja -C $B install-cxx install-cxxabi install-unwind install-cxx-headers
echo CXXBUILD-DONE
