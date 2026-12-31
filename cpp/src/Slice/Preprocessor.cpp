// Copyright (c) ZeroC, Inc.

#include "Preprocessor.h"
#include "../Ice/ConsoleUtil.h"
#include "../Ice/FileUtil.h"
#include "Ice/StringConverter.h"
#include "Ice/StringUtil.h"
#include "Ice/UUID.h"
#include "Util.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <optional>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>

#ifdef _WIN32
#    include <io.h>
#    include <share.h>
#else
#    include <sys/wait.h>
#    include <unistd.h>
#endif

using namespace std;
using namespace Slice;
using namespace IceInternal;

namespace
{
    // Atomically create and open a new file for read/write, failing if the file already exists or, on POSIX, if the
    // path resolves to a symlink. This avoids the TOCTOU race that a name-then-open sequence would otherwise expose
    // to a local attacker who could plant a symlink at the generated path.
#ifdef _WIN32
    FILE* openExclusive(const wchar_t* path)
    {
        int fd = -1;
        // _O_TEMPORARY tells the CRT to delete the file when the last file descriptor is closed -- this avoids the
        // need for a separate, racy unlink-by-name in close().
        if (::_wsopen_s(
                &fd,
                path,
                _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY | _O_TEMPORARY,
                _SH_DENYRW,
                _S_IREAD | _S_IWRITE) != 0)
        {
            return nullptr;
        }
        FILE* fp = ::_fdopen(fd, "w+");
        if (!fp)
        {
            ::_close(fd);
        }
        return fp;
    }
#else
    FILE* openExclusive(const char* path)
    {
        int fd = ::open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW, S_IRUSR | S_IWUSR);
        if (fd == -1)
        {
            return nullptr;
        }
        // Unlink immediately so the file is anonymous: the inode survives via our descriptor and the kernel
        // releases it on close. ENOENT means another process already removed the entry, leaving us in the same
        // state; any other unlink error is fatal because the caller has no path to retry cleanup.
        if (::unlink(path) != 0 && errno != ENOENT)
        {
            ::close(fd);
            return nullptr;
        }
        FILE* fp = ::fdopen(fd, "w+");
        if (!fp)
        {
            ::close(fd);
        }
        return fp;
    }
#endif

    // Splits mcpp's error output into messages, each diagnostic with the lines that follow it, and drops mcpp's
    // warnings about CR+LF line endings and a missing final newline.
    vector<string> splitMcppMessages(const string& message)
    {
        vector<string> messages;
        bool filtered = false;
        string::size_type start = 0;
        string::size_type end;
        while ((end = message.find('\n', start)) != string::npos)
        {
            string_view line{message.data() + start, end - start};
            start = end + 1;

            // mcpp indents the lines that follow each diagnostic, such as the offending source line and the include
            // chain. An #error diagnostic also has an empty line, since the #error text ends with its own newline.
            if (line.empty() || line.front() == ' ')
            {
                if (!filtered)
                {
                    messages.back() += '\n';
                    messages.back() += line;
                }
                continue;
            }

            filtered = line.find("warning:") != string_view::npos &&
                       (line.find("Converted [CR+LF] to [LF]") != string_view::npos ||
                        line.find("no newline, supplemented newline") != string_view::npos);
            if (!filtered)
            {
                messages.emplace_back(line);
            }
        }
        return messages;
    }

    // Parses a message of mcpp's error output into a diagnostic, or returns nullopt when the message isn't one. A
    // diagnostic starts with a '<file>:<line>: <severity>: <text>' line, where severity is 'error', 'fatal error', or
    // 'warning', and continues with lines such as the offending source line.
    optional<Diagnostic> parseMcppDiagnostic(string_view message)
    {
        // The first line has the location, severity, and text, and the lines after it continue the message.
        string_view text = message.substr(0, message.find('\n'));

        // The file name can itself contain ':', as in 'C:\', so the location ends at the first ':<line>: '.
        const char* textEnd = text.data() + text.size();
        size_t colon = text.find(':');
        int line = 0;
        string_view rest;
        while (colon != string_view::npos)
        {
            auto [lineEnd, result] = from_chars(text.data() + colon + 1, textEnd, line);
            rest = string_view{lineEnd, static_cast<size_t>(textEnd - lineEnd)};
            if (result == errc{} && rest.substr(0, 2) == ": ")
            {
                break;
            }
            colon = text.find(':', colon + 1);
        }

        // A line without a location, such as mcpp's error count, isn't a diagnostic.
        if (colon == string_view::npos)
        {
            return nullopt;
        }
        rest.remove_prefix(2);

        constexpr string_view warningPrefix = "warning: ";
        constexpr string_view errorPrefix = "error: ";
        constexpr string_view fatalErrorPrefix = "fatal error: ";
        Diagnostic::Severity severity;
        if (rest.substr(0, warningPrefix.size()) == warningPrefix)
        {
            severity = Diagnostic::Severity::Warning;
            rest.remove_prefix(warningPrefix.size());
        }
        else if (rest.substr(0, errorPrefix.size()) == errorPrefix)
        {
            severity = Diagnostic::Severity::Error;
            rest.remove_prefix(errorPrefix.size());
        }
        else if (rest.substr(0, fatalErrorPrefix.size()) == fatalErrorPrefix)
        {
            severity = Diagnostic::Severity::Error;
            rest.remove_prefix(fatalErrorPrefix.size());
        }
        else
        {
            // mcpp writes a severity after each location.
            assert(false);
            return nullopt;
        }
        return Diagnostic{
            severity,
            SourceSpan{string{text.substr(0, colon)}, line, 0, line, 0},
            string{rest} + string{message.substr(text.size())}};
    }
}

//
// mcpp defines
//
namespace Slice
{
    enum Outdest
    {
        Out = 0,
        Err = 1,
        Dbg = 2,
        Num_Outdest = 3
    };
}

extern "C" int mcpp_lib_main(int argc, char** argv);
extern "C" void mcpp_use_mem_buffers(int tf);
extern "C" char* mcpp_get_mem_buffer(Outdest od);

Slice::Preprocessor::Preprocessor(
    const string& fileName,
    const vector<string>& args,
    DiagnosticHandler diagnosticHandler)
    : _fileName(fullPath(fileName)),
      _args(args),
      _diagnosticHandler(std::move(diagnosticHandler))
{
}

Slice::Preprocessor::~Preprocessor()
{
    if (_cppHandle != nullptr)
    {
        // The temp file deletes itself when the descriptor is closed. On POSIX, tmpfile() returns an
        // already-unlinked file and the CWD fallback unlinks after open; on Windows, openExclusive opens
        // with _O_TEMPORARY. fclose is the only cleanup needed.
        int status = fclose(_cppHandle);
        _cppHandle = nullptr;
        if (status != 0)
        {
            _diagnosticHandler(
                {Diagnostic::Severity::Warning,
                 SourceSpan{_fileName},
                 "failed to close preprocessor file: " + IceInternal::lastErrorToString()});
        }
    }
}

string
Slice::Preprocessor::getBaseName()
{
    string base(_fileName);
    string::size_type pos = base.rfind('.');
    if (pos != string::npos)
    {
        base.erase(pos);
    }
    return base;
}

string
Slice::Preprocessor::normalizeIncludePath(const string& path)
{
    string result = path;

#ifdef _WIN32
    //
    // MCPP does not handle "-IC:/" well as an include path.
    //
    if (path.size() != 3 || !((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) ||
        path[1] != ':' || path[2] != '\\')
#endif
    {
        replace(result.begin(), result.end(), '\\', '/');
    }

    string::size_type startReplace = 0;
#ifdef _WIN32
    //
    // For UNC paths we need to ensure they are in the format that is
    // used by MCPP. IE. "//MACHINE/PATH"
    //
    if (result.find("//") == 0)
    {
        startReplace = 2;
    }
#endif
    string::size_type pos;
    while ((pos = result.find("//", startReplace)) != string::npos)
    {
        result.replace(pos, 2, "/");
    }

    if (result == "/" ||
        (result.size() == 3 && IceInternal::isAlpha(result[0]) && result[1] == ':' && result[2] == '/'))
    {
        return result;
    }

    if (result.size() > 1 && result[result.size() - 1] == '/')
    {
        result.erase(result.size() - 1);
    }

    return result;
}

namespace
{
    // mcpp reports a bad macro name without a source location, so it can't be parsed as a diagnostic.
    bool validateMacroNames(const vector<string>& args, const DiagnosticHandler& diagnosticHandler)
    {
        bool valid = true;
        for (size_t i = 0; i < args.size(); ++i)
        {
            string_view arg = args[i];
            // The Slice compilers join options and their arguments, but libSlice callers can pass them separately.
            if (arg == "-I")
            {
                ++i; // The include directory can itself start with -D or -U.
                continue;
            }

            string_view option = arg.substr(0, 2);
            if (option != "-D" && option != "-U")
            {
                continue;
            }

            string_view name = arg.substr(2);
            if (name.empty() && i + 1 < args.size() && args[i + 1].compare(0, 1, "-") != 0)
            {
                name = args[++i];
            }
            if (option == "-D")
            {
                // Leave function-like macro parameters and the replacement text to mcpp.
                name = name.substr(0, name.find_first_of("(="));
            }
            if (name.empty() || isDigit(name.front()) ||
                !all_of(name.begin(), name.end(), [](char c) { return isAlpha(c) || isDigit(c) || c == '_'; }))
            {
                diagnosticHandler(
                    {Diagnostic::Severity::Error,
                     SourceSpan{"<command-line>"},
                     "invalid macro name '" + string{name} + "' for " + string{option}});
                valid = false;
            }
        }
        return valid;
    }

    vector<string> baseArgs(vector<string> args, const string& languageArg, const string& fileName)
    {
        // -C keep comments
        args.emplace_back("-C");

        // UTF-8 encoding
        args.emplace_back("-e");
        args.emplace_back("en_us.utf8");

        // Define version macros __ICE_VERSION__ is preferred. We keep ICE_VERSION for backward compatibility
        // with 3.5.0.
        const string version[2] = {"ICE_VERSION", "__ICE_VERSION__"};
        for (const auto& i : version)
        {
            ostringstream os;
            os << "-D" << i << "=" << ICE_INT_VERSION;
            args.push_back(os.str());
        }

        args.push_back(languageArg);
        args.push_back(fileName);
        return args;
    }
}

FILE*
Slice::Preprocessor::preprocess(const string& languageArg)
{
    checkInputFile();
    if (!validateMacroNames(_args, _diagnosticHandler))
    {
        return nullptr;
    }

    // Build arguments list.
    vector<string> args = baseArgs(_args, languageArg, _fileName);
    const char** argv = new const char*[args.size() + 1];
    argv[0] = "mcpp";
    for (unsigned int i = 0; i < args.size(); ++i)
    {
        argv[i + 1] = args[i].c_str();
    }

    // Call mcpp using memory buffer.
    mcpp_use_mem_buffers(1);
    int status = mcpp_lib_main(static_cast<int>(args.size()) + 1, const_cast<char**>(argv));
    delete[] argv;

    // Display any errors.
    char* err = mcpp_get_mem_buffer(Err);
    if (err)
    {
        for (const auto& message : splitMcppMessages(err))
        {
            if (auto diagnostic = parseMcppDiagnostic(message))
            {
                _diagnosticHandler(*diagnostic);
            }
            else
            {
                consoleErr << message << endl;
            }
        }
    }

    if (status == 0)
    {
        //
        // Write output to temporary file.
        //
        char* buf = mcpp_get_mem_buffer(Out);

        //
        // First try to open a temporary file in the 'tmp' directory.
        //
#ifdef _WIN32
        //
        // We use a unique id as the tmp file name prefix to avoid problems with this code being called concurrently
        // from several processes, otherwise there is a chance that two processes call _wtempnam before any of them
        // opens the file and they will end up using the same tmp file. We then open the file with O_EXCL to atomically
        // create it -- this closes the TOCTOU window between _wtempnam returning a name and our opening it. The
        // _O_TEMPORARY flag inside openExclusive causes the file to be deleted automatically when the descriptor is
        // closed, so we don't need to retain the path past this point.
        //
        wchar_t* name = _wtempnam(nullptr, Ice::stringToWstring("slice-" + Ice::generateUUID()).c_str());
        if (name)
        {
            _cppHandle = openExclusive(name);
            free(name);
        }
#else
        _cppHandle = tmpfile();
#endif

        // If that fails try to open file in current directory. openExclusive immediately unlinks the file on POSIX
        // and sets _O_TEMPORARY on Windows, so the path is only used during the open attempt.
        if (_cppHandle == nullptr)
        {
#ifdef _WIN32
            _cppHandle = openExclusive(Ice::stringToWstring("slice-" + Ice::generateUUID()).c_str());
#else
            _cppHandle = openExclusive((".slice-" + Ice::generateUUID()).c_str());
#endif
        }

        if (_cppHandle != nullptr)
        {
            if (buf)
            {
                [[maybe_unused]] auto _ = ::fwrite(buf, strlen(buf), 1, _cppHandle);
            }
            ::rewind(_cppHandle); // NOLINT(cert-msc24-c,cert-msc33-c)
        }
        else
        {
            // Calling this again causes the memory buffers to be freed.
            mcpp_use_mem_buffers(1);
            throw runtime_error("could not open temporary file for preprocessor output");
        }
    }

    // Calling this again causes the memory buffers to be freed.
    mcpp_use_mem_buffers(1);

    return _cppHandle;
}

void
Slice::Preprocessor::checkInputFile()
{
    string base(_fileName);
    string suffix;
    string::size_type pos = base.rfind('.');
    if (pos != string::npos)
    {
        suffix = IceInternal::toLower(base.substr(pos));
    }
    if (suffix != ".ice")
    {
        throw runtime_error("input file '" + _fileName + "' must end with '.ice'");
    }

    ifstream test(IceInternal::streamFilename(_fileName).c_str());
    if (!test)
    {
        throw runtime_error("cannot open '" + _fileName + "' for reading");
    }
    test.close();
}
