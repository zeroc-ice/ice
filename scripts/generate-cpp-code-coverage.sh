#!/bin/sh

set -e

# Generates a code coverage report for the C++ libraries and executables using llvm-cov.
# The script builds the current working directory and the native extensions of Python, Ruby, PHP, and on macOS Swift,
# runs every Slice compiler on every Slice file, runs the tests of C++ and of these language mappings, and writes the
# report to coverage/html.

export CPPFLAGS="-fprofile-instr-generate -fcoverage-mapping"
export LDFLAGS="-fprofile-instr-generate"
export LLVM_PROFILE_FILE="${PWD}/coverage/%m.profraw"
export OPTIMIZE=no

case "$(uname)" in
    Darwin)
        ncpu=$(sysctl -n hw.ncpu)
        build() { make "-j$ncpu" "$@"; }
        llvm_profdata() { xcrun llvm-profdata "$@"; }
        llvm_cov() { xcrun llvm-cov "$@"; }
        ;;
    Linux)
        ncpu=$(nproc)
        # The instrumentation flags are clang's, and the llvm tools on the PATH must match its version. The Debian
        # rules prefix CXX with the target triple, which clang doesn't install, so the build sets the platform's
        # compiler directly.
        export CXX=clang++
        build() { make "-j$ncpu" "$(dpkg --print-architecture)_cxx=clang++" "$@"; }
        llvm_profdata() { llvm-profdata "$@"; }
        llvm_cov() { llvm-cov "$@"; }
        ;;
    *)
        echo "This script is only supported on macOS and Linux; on Windows, use generate-cpp-code-coverage.ps1"
        exit 1
        ;;
esac

usage() {
    echo "usage: $0 [-h|--help]"
}

case "$1" in
    -h|--help)
        usage
        echo ""
        echo "Generates one code coverage report for the libraries in lib, the executables in bin, and the native"
        echo "extensions of Python, Ruby, PHP, and on macOS Swift. The report counts the header code that only the tests"
        echo "use, but not the test code itself."
        echo "The script builds the current working directory and these extensions with code coverage instrumentation,"
        echo "runs every Slice compiler on every Slice file, runs the tests of C++ and of these language mappings, and"
        echo "generates the report in coverage/html. It needs the Python, Ruby, and PHP toolchains, and on macOS the Swift"
        echo "toolchain."
        echo ""
        echo "example:"
        echo "  cd cpp && ../scripts/generate-cpp-code-coverage.sh"
        echo "  open coverage/html/index.html"
        echo ""
        echo "On Linux, the script supports only Debian and Ubuntu. It builds with clang++ and needs llvm-profdata and"
        echo "llvm-cov of the same version."
        exit 0
        ;;
    "")
        ;;
    *)
        usage
        exit 1
        ;;
esac

if [ ! -e "Makefile" ]; then
    echo "Makefile not found"
    exit 1
fi

if [ ! -e "allTests.py" ]; then
    echo "allTests.py not found"
    exit 1
fi

rm -rf coverage

echo "Building with code coverage..."
# distclean, unlike clean, also removes the Slice compilers, so they're rebuilt with instrumentation.
make distclean
build
# The Python, Ruby, and PHP extensions link the instrumented C++ libraries.
for mapping in python ruby php; do
    make -C "../$mapping" clean
    build -C "../$mapping"
done
if [ "$(uname)" = Darwin ]; then
    # The Swift test driver links the instrumented C++ libraries statically, and -profile-generate links in the
    # profiling runtime. The C++ flags instrument the Objective-C++ glue of IceImpl. SwiftPM's sandbox keeps
    # slice2swift from writing its profile, so each run logs an error; the Slice compiler pass covers slice2swift.
    make -C ../swift clean
    swift build --package-path ../swift/test --configuration debug -Xswiftc -profile-generate \
        -Xcxx -fprofile-instr-generate -Xcxx -fcoverage-mapping
fi

python3 ../scripts/run-slice-compilers.py bin

echo "Running tests..."
python3 allTests.py --all --workers="$ncpu"
for mapping in python ruby php; do
    (cd "../$mapping" && python3 allTests.py --all --workers="$ncpu")
done
if [ "$(uname)" = Darwin ]; then
    # The Swift tests run one at a time: each one starts with swift run, which locks the build directory.
    (cd ../swift && python3 allTests.py --all)
fi

echo "Merging coverage data..."
llvm_profdata merge -o coverage/default.profdata coverage/*.profraw
rm -f coverage/*.profraw

# Each library once, through its versioned file rather than its symlinks, the executables in bin, the test
# executables and plugins, and the native extensions. The report leaves out the test code itself, but the tests
# instantiate header templates and inline functions that the libraries don't.
set --
for object in lib/lib*.dylib lib/*/lib*.so* bin/* $(find test -path '*/build/*' -type f) \
    ../python/python/IcePy*.so ../ruby/ruby/IceRuby.* ../php/lib/ice.so ../swift/test/.build/debug/TestDriver; do
    if [ -f "$object" ] && [ ! -L "$object" ] && [ -x "$object" ]; then
        # llvm-cov takes the first object as a plain argument, and the others with -object.
        if [ $# -eq 0 ]; then
            set -- "$object"
        else
            set -- "$@" -object "$object"
        fi
    fi
done

echo "Generating coverage report..."
# Clang also instruments third-party headers that aren't system headers, such as those of Homebrew, Python, Ruby, and
# PHP, so the report keeps only the files under the repository root. It leaves out the test code, the generated code,
# and the copies of the C++ headers that the Swift build unpacks from the xcframeworks.
root=$(cd .. && pwd)
ignore="^(${PWD}/(test|.*/generated)|${root}/swift/test/\.build)/"
llvm_cov show "$@" -instr-profile=coverage/default.profdata -format=html -ignore-filename-regex="$ignore" \
    -output-dir=coverage/html "$root"
llvm_cov report "$@" -instr-profile=coverage/default.profdata -ignore-filename-regex="$ignore" "$root" \
    > coverage/report.txt
echo "Coverage report generated in coverage/html/index.html"
