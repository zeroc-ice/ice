// Copyright (c) ZeroC, Inc.

#ifndef PREPROCESSOR_H
#define PREPROCESSOR_H

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace Slice
{
    struct Diagnostic;

    class Preprocessor final
    {
    public:
        /// @param diagnosticHandler Receives each error and warning of the preprocessor. nullptr, the default, writes
        /// them to standard error.
        Preprocessor(
            const std::string& fileName,
            const std::vector<std::string>& args,
            std::function<void(const Diagnostic&)> diagnosticHandler = nullptr);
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
        const std::function<void(const Diagnostic&)> _diagnosticHandler;
        FILE* _cppHandle{nullptr};
    };
}

#endif
