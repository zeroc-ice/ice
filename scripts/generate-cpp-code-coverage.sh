#!/bin/sh

set -e

# Generates code coverage reports with llvm-cov for the Ice C++ libraries and executables, for the Slice compilers, and
# for the native extensions of Python, Ruby, PHP, and on macOS Swift. The script builds the current working directory
# and these extensions, runs every Slice compiler on every Slice file, runs the tests of C++ and of these language
# mappings, and writes each report to coverage/<report>.

export CPPFLAGS="-fprofile-instr-generate -fcoverage-mapping"
export LDFLAGS="-fprofile-instr-generate"
# Each report counts only the runs meant for it, so each run writes its coverage data to the profiles directory of its
# report: the Slice compilers also compile some of the Ice sources, and the extensions load the Ice libraries. An Ice
# source that only the Slice compilers use is therefore uncovered in the Ice C++ report.
profiles="${PWD}/coverage/profiles"
export LLVM_PROFILE_FILE="$profiles/slice/%m.profraw"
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
        echo "Generates code coverage reports for the Ice libraries and executables in lib and bin, for the Slice"
        echo "compilers, and for the native extensions of Python, Ruby, PHP, and on macOS Swift. Each report counts the"
        echo "header code that only its tests use, but not the test code itself."
        echo "The script builds the current working directory and these extensions with code coverage instrumentation,"
        echo "runs every Slice compiler on every Slice file, runs the tests of C++ and of these language mappings, and"
        echo "generates the reports in coverage/cpp, coverage/slice, coverage/icepy, coverage/iceruby, coverage/icephp,"
        echo "and on macOS coverage/iceimpl. It needs the Python, Ruby, and PHP toolchains, and on macOS the Swift"
        echo "toolchain."
        echo ""
        echo "example:"
        echo "  cd cpp && ../scripts/generate-cpp-code-coverage.sh"
        echo "  open coverage/cpp/html/index.html"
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
# These tests only run Slice compilers.
compiler_tests="Slice/(dependencies|errorDetection|headers|unicodePaths|utf8BOM)$"
LLVM_PROFILE_FILE="$profiles/cpp/%m.profraw" python3 allTests.py --all --workers="$ncpu" --rfilter="$compiler_tests"
python3 allTests.py --all --workers="$ncpu" --filter="$compiler_tests"
(cd ../python && LLVM_PROFILE_FILE="$profiles/icepy/%m.profraw" python3 allTests.py --all --workers="$ncpu")
# The second Python run compiles the Slice files at runtime, with Ice.loadSlice, instead of using the generated code.
(cd ../python && LLVM_PROFILE_FILE="$profiles/icepy/%m.profraw" python3 allTests.py --all --workers="$ncpu" \
    --load-slice)
(cd ../ruby && LLVM_PROFILE_FILE="$profiles/iceruby/%m.profraw" python3 allTests.py --all --workers="$ncpu")
(cd ../php && LLVM_PROFILE_FILE="$profiles/icephp/%m.profraw" python3 allTests.py --all --workers="$ncpu")
if [ "$(uname)" = Darwin ]; then
    # The Swift tests run one at a time: each one starts with swift run, which locks the build directory.
    (cd ../swift && LLVM_PROFILE_FILE="$profiles/iceimpl/%m.profraw" python3 allTests.py --all)
fi

# Writes the report $1 from its coverage data. The other arguments select the objects, with -object, and the source
# directories, with -sources. Clang also instruments third-party headers that aren't system headers, such as those of
# Homebrew, Python, Ruby, and PHP, so each report keeps only its own source directories.
write_report() {
    report=$1
    shift
    echo "Generating the $report coverage report..."
    llvm_profdata merge -o "$profiles/$report.profdata" "$profiles/$report"/*.profraw
    llvm_cov show -instr-profile="$profiles/$report.profdata" -format=html -output-dir="coverage/$report/html" "$@"
    llvm_cov report -instr-profile="$profiles/$report.profdata" "$@" > "coverage/$report/report.txt"
}

# Each library once, through its versioned file rather than its symlinks, the executables in bin but the Slice
# compilers, and the test executables and plugins. The report leaves out the test code itself, but the tests
# instantiate header templates and inline functions that the libraries don't.
set --
for object in lib/lib*.dylib lib/*/lib*.so* bin/* $(find test -path '*/build/*' -type f); do
    case "$object" in
        bin/slice2*) continue ;;
    esac
    if [ -f "$object" ] && [ ! -L "$object" ] && [ -x "$object" ]; then
        set -- "$@" -object "$object"
    fi
done
write_report cpp "$@" -ignore-filename-regex="^${PWD}/(test|.*/generated|src/Slice|src/slice2[a-z]+)/" -sources "$PWD"

# The Slice compilers also compile some of the Ice sources. The Slice report leaves them out, except OutputUtil, which
# the compilers write their generated code with.
write_report slice -object bin/slice2cpp -object bin/slice2cs -object bin/slice2java -object bin/slice2js \
    -object bin/slice2matlab -object bin/slice2php -object bin/slice2py -object bin/slice2rb -object bin/slice2swift \
    -sources "$PWD/src/Slice" "$PWD"/src/slice2* "$PWD"/src/Ice/OutputUtil.*

root=$(cd .. && pwd)
write_report icepy -object ../python/python/IcePy*.so -sources "$root/python/modules"
write_report iceruby -object ../ruby/ruby/IceRuby.* -sources "$root/ruby/src"
write_report icephp -object ../php/lib/ice.so -sources "$root/php/src"
if [ "$(uname)" = Darwin ]; then
    write_report iceimpl -object ../swift/test/.build/debug/TestDriver -sources "$root/swift/src/IceImpl"
fi
echo "Coverage reports generated in coverage/<report>/html/index.html"
