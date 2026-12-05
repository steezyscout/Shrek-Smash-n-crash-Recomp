# source this: puts the port's toolchain (LLVM-MinGW 20261104 ucrt, CMake 4.4.5) and ninja first on PATH
TC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PATH="$TC/llvm-mingw/bin:$TC/cmake/bin:$PATH"
export CC=clang CXX=clang++
