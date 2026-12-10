// Copyright (c) ZeroC, Inc.

#include "Ice/Demangle.h"

#ifndef _MSC_VER
#    include <cstdlib>
#    include <cxxabi.h>
#endif

using namespace std;

string
IceInternal::demangle(const char* name)
{
#ifndef _MSC_VER
    int status;
    char* demangled = abi::__cxa_demangle(name, nullptr, nullptr, &status);
    if (status == 0) // success
    {
        string result{demangled};
        std::free(demangled);
        return result;
    }
#endif
    return name; // keep the original name
}
