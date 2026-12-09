// Copyright (c) ZeroC, Inc.

#ifndef SLICE_UTIL_H
#define SLICE_UTIL_H

#include "../Ice/OutputUtil.h"
#include "Parser.h"

namespace Slice
{
    std::string normalizePath(const std::string& path);
    std::string fullPath(const std::string& path);
    std::string changeInclude(const std::string& path, const std::vector<std::string>& includePaths);
    std::string removeExtension(const std::string& path);
    std::string baseName(const std::string& path);
    std::string dirName(const std::string& path);

    /// Converts a string to Pascal case. For example, "myClass" becomes "MyClass".
    std::string toPascalCase(const std::string& s);

    /// Converts a string to camel case. For example, "MyClass" becomes "myClass".
    std::string toCamelCase(const std::string& s);

    /// An error or warning reported by the Slice preprocessor or parser.
    struct Diagnostic
    {
        enum class Severity
        {
            /// An error reported by the parser.
            Error,

            /// A warning reported by the preprocessor or parser.
            Warning,

            /// An error reported by the preprocessor.
            PreprocessorError,

            /// An error after which the preprocessor stops.
            PreprocessorFatalError
        };

        Severity severity;

        /// The text the diagnostic is about. Its filename is empty when the diagnostic isn't about a file, and its
        /// lines are 0 when it isn't about a line. A preprocessor diagnostic has a line but no columns: its span is
        /// empty, at the start of that line.
        SourceSpan span;

        std::string message;

        /// The lines the preprocessor writes after a diagnostic, such as the offending source line and the include
        /// chain, or empty.
        std::string trailer;
    };

    /// Sends each diagnostic of the preprocessor and parser to @p handler instead of writing it to standard error. The
    /// handler applies to the whole process, and a null handler restores standard error.
    void setDiagnosticHandler(std::function<void(const Diagnostic&)> handler);

    void emitError(const SourceSpan& span, std::string_view message);
    void emitWarning(const SourceSpan& span, std::string_view message);

    /// Emits a message of mcpp's error output, such as a diagnostic or mcpp's error count. A diagnostic starts with a
    /// '<file>:<line>: <severity>: <text>' line, where severity is 'error', 'fatal error', or 'warning', and continues
    /// with lines such as the offending source line. The diagnostic handler receives the diagnostics, and the other
    /// messages go to standard error.
    void emitMcppMessage(std::string_view message);

    /// Splits mcpp's error output into messages, each diagnostic with the lines that follow it, and drops mcpp's
    /// warnings about CR+LF line endings and a missing final newline.
    std::vector<std::string> splitMcppMessages(const std::string& message);
    void printGeneratedHeader(IceInternal::Output& out, std::string_view path, std::string_view commentStyle = "//");
#ifdef _WIN32
    std::vector<std::string> argvToArgs(int argc, wchar_t* argv[]);
#else
    std::vector<std::string> argvToArgs(int argc, char* argv[]);
#endif

    enum EscapeMode
    {
        UCN,
        Octal,
        ShortUCN,
        Matlab,
        EC6UCN
    };

    // Parameters:
    // const string& value: input string provided by Slice Parser
    // const string& nonPrintableEscaped: which of \a, \b, \f, \n, \r, \t, \v, \0 (null), \x20 (\s), \x1b (\e) are
    //                                    escaped in the target language
    //                                    Warning: don't include \0 if the target language recognizes octal escapes
    // const string& printableEscaped: additional printable ASCII characters other than \ and the string delimiter
    //                                 that need to be escaped
    // EscapeMode escapeMode: whether we generate both UCNs, octal escape sequences, only short UCNs (\unnnn),
    //                        Matlab syntax, or ECMAScript 6-style UCNs with \u{...} for astral characters.
    // unsigned char cutOff: characters < cutOff other than the nonPrintableEscaped are generated as
    //                       octal escape sequences, regardless of escapeMode.
    std::string toStringLiteral(
        const std::string& value,
        const std::string& nonPrintableEscaped,
        const std::string& printableEscaped,
        EscapeMode escapeMode,
        unsigned char cutOff);

    std::vector<std::string> splitScopedName(const std::string& scoped);

    /// Returns "an" if @p s starts with a vowel and "a" otherwise.
    std::string getArticleFor(const std::string& s);

    /// Returns the 'kindOf' string for the provided Slice definition, but correctly pluralized.
    /// @see Contained::kindOf
    std::string pluralKindOf(const ContainedPtr& p);

    bool isProxyType(const TypePtr& type);

    // Is this the first element defined in its container?
    bool isFirstElement(const ContainedPtr& p);

    /// Returns the first sentence in the provided list of lines.
    std::string getFirstSentence(const StringList& lines);

    /// Checks if @p param collides with any mapped name in @p params. If yes, return param followed by an underscore;
    /// otherwise, return param as is.
    /// @param params The parameter list to check against.
    /// @param param The parameter name to check.
    /// @return The parameter name, possibly modified to avoid collisions.
    std::string getEscapedParamName(const ParameterList& params, std::string_view param);

    /// Gets the name of a Slice type, e.g. "int", "string", "::M::MyClass", etc.
    /// @param type The type.
    /// @return The fully qualified name of the type.
    std::string getTypeScopedName(const TypePtr& type);

    [[nodiscard]] std::string relativePath(const std::string& path1, const std::string& path2);

    /// Escapes a file name for use in a double-quoted XML attribute value.
    /// @param name The file name to escape.
    /// @return The escaped file name.
    [[nodiscard]] std::string escapeXMLAttribute(std::string_view name);

    /// The DependencyGenerator class is used to collect dependencies of Slice units.
    class DependencyGenerator final
    {
    public:
        void addDependenciesFor(const UnitPtr& unit);

        /// Records a Makefile rule for a file that is generated from the specified source. The rule's prerequisites
        /// are the dependencies recorded for the source by addDependenciesFor.
        ///
        /// @param source The source file that the target is generated from.
        /// @param target The generated file, used as the Makefile target.
        void addMakefileRule(const std::string& source, const std::string& target);

        /// Writes the dependencies in Makefile format to the specified file. If 'dependFile' is empty, it writes the
        /// dependencies to standard output instead.
        ///
        /// This method writes one rule for each target recorded with addMakefileRule.
        ///
        /// @param dependFile The file to write the dependencies to or empty to write to standard output.
        void writeMakefileDependencies(const std::string& dependFile);

        /// Writes the dependencies in XML format to the specified file. If 'dependFile' is empty, it writes the
        /// dependencies to standard output instead.
        ///
        /// This method writes the dependencies for all visited units in a single XML document.
        ///
        /// @param dependFile The file to write the dependencies to or empty to write to standard output.
        void writeXMLDependencies(const std::string& dependFile);

        /// Writes the dependencies in JSON format to the specified file. If 'dependFile' is empty, it writes the
        /// dependencies to standard output instead.
        ///
        /// This method writes the dependencies for all visited units in a single JSON document.
        ///
        /// @param dependFile The file to write the dependencies to or empty to write to standard output.
        void writeJSONDependencies(const std::string& dependFile);

    private:
        std::map<std::string, StringList> _dependencyMap;

        // The rules recorded by addMakefileRule: (source, target) pairs, in recording order.
        std::vector<std::pair<std::string, std::string>> _makefileRules;
    };

    /// Helper method to create the directory structure for a package path.
    /// This method creates all necessary directories for the specified package path,
    /// relative to the given output path. The output path must be an existing directory.
    ///
    /// @param packagePath The package path to create, relative to @p outputPath.
    /// @param outputPath  The base output directory. Must already exist.
    void createPackagePath(const std::string& packagePath, const std::string& outputPath);
}
#endif
