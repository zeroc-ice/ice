// Copyright (c) ZeroC, Inc.

#ifndef PREPROCESSOR_H
#define PREPROCESSOR_H

#include "Parser.h"

#include <cstdio>
#include <string>
#include <vector>

namespace Slice
{
    class Preprocessor final
    {
    public:
        /// @param diagnosticHandler Receives each error and warning of the preprocessor.
        Preprocessor(
            const std::string& fileName,
            const std::vector<std::string>& args,
            DiagnosticHandler diagnosticHandler = writeDiagnostic);
        Preprocessor(const Preprocessor&) = delete;
        Preprocessor& operator=(const Preprocessor&) = delete;
        ~Preprocessor();

        FILE* preprocess(const std::string& languageArg = "");

        std::string getBaseName();

        static std::string normalizeIncludePath(const std::string& path);

    private:
        void checkInputFile();

        const std::string _fileName;
        const std::vector<std::string> _args;
        const DiagnosticHandler _diagnosticHandler;
        FILE* _cppHandle{nullptr};
    };
}

#endif
