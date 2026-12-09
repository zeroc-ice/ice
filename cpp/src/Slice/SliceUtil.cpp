// Copyright (c) ZeroC, Inc.

#include "../Ice/ConsoleUtil.h"
#include "../Ice/FileUtil.h"
#include "FileTracker.h"
#include "Ice/StringUtil.h"
#include "Util.h"
#include <algorithm>
#include <cassert>
#include <cctype>
#include <charconv>
#include <climits>
#include <cstring>
#include <iomanip>
#include <optional>

#ifndef _MSC_VER
#    include <unistd.h> // For readlink()
#endif

using namespace std;
using namespace Slice;
using namespace IceInternal;

namespace
{
    void writeDependencies(const string& dependencies, const string& dependFile)
    {
        if (dependFile.empty())
        {
            consoleOut << dependencies << flush;
        }
        else
        {
            ofstream of(IceInternal::streamFilename(dependFile).c_str()); // dependFile is a UTF-8 string
            if (!of)
            {
                ostringstream os;
                os << "cannot open file '" << dependFile << "': " << IceInternal::errorToString(errno);
                throw Slice::FileException(os.str());
            }
            of << dependencies;
            of.close();
        }
    }

    // Escapes a file name and wraps it in double quotes, to produce a JSON string.
    string toJSONString(string_view name)
    {
        ostringstream os;
        os << '"';
        for (char c : name)
        {
            switch (c)
            {
                case '"':
                    os << "\\\"";
                    break;
                case '\\':
                    os << "\\\\";
                    break;
                case '\b':
                    os << "\\b";
                    break;
                case '\f':
                    os << "\\f";
                    break;
                case '\n':
                    os << "\\n";
                    break;
                case '\r':
                    os << "\\r";
                    break;
                case '\t':
                    os << "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        // The remaining control characters have no short escape sequence.
                        os << "\\u" << setfill('0') << setw(4) << hex << static_cast<int>(static_cast<unsigned char>(c))
                           << dec;
                    }
                    else
                    {
                        // Any other character is written as is, including the bytes of a multi-byte UTF-8 sequence.
                        os << c;
                    }
                    break;
            }
        }
        os << '"';
        return os.str();
    }

    // Escapes a file name for use in a Makefile rule, following the escaping rules GCC uses in the dependency
    // files it emits: '$' becomes '$$'; '#', space, and tab get a preceding backslash; and backslashes
    // immediately preceding a space or tab are doubled.
    string escapeMakefilePath(string_view name)
    {
        ostringstream os;
        size_t backslashes = 0;
        for (char c : name)
        {
            switch (c)
            {
                case ' ':
                case '\t':
                    for (size_t i = 0; i < backslashes; ++i)
                    {
                        os << '\\';
                    }
                    os << '\\';
                    break;
                case '#':
                    os << '\\';
                    break;
                case '$':
                    os << '$';
                    break;
                default:
                    break;
            }
            backslashes = (c == '\\') ? backslashes + 1 : 0;
            os << c;
        }
        return os.str();
    }
}

string
Slice::normalizePath(const string& path)
{
    string result = path;

    replace(result.begin(), result.end(), '\\', '/');

    string::size_type startReplace = 0;
#ifdef _WIN32
    //
    // For UNC paths we need to ensure they are in the format that is
    // returned by MCPP. IE. "//MACHINE/PATH"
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
    pos = 0;
    while ((pos = result.find("/./", pos)) != string::npos)
    {
        result.erase(pos, 2);
    }
    pos = 0;
    while ((pos = result.find("/..", pos)) != string::npos)
    {
        string::size_type last = result.find_last_of('/', pos - 1);
        if (last != string::npos && result.substr(last, 4) != "/../")
        {
            result.erase(last, pos - last + 3);
            pos = last;
        }
        else
        {
            ++pos;
        }
    }

    if (result.size() > 1) // Remove trailing "/" or "/."
    {
        if (result[result.size() - 1] == '/')
        {
            result.erase(result.size() - 1);
        }
        else if (result[result.size() - 2] == '/' && result[result.size() - 1] == '.')
        {
            result.erase(result.size() - (result.size() == 2 ? 1 : 2));
        }
    }
    return result;
}

string
Slice::fullPath(const string& path)
{
    //
    // This function returns the canonicalized absolute pathname of
    // the given path.
    //
    // It is used for instance used to normalize the paths provided
    // with -I options. Like mcpp, we need to follow the symbolic
    // links to ensure changeInclude works correctly. For example, it
    // must be possible to specify -I/opt/Ice-3.6 where Ice-3.6 is
    // symbolic link to Ice-3.6.0 (if we don't do the same as mcpp,
    // the generated headers will contain a full path...)
    //

    string result = path;
    if (!IceInternal::isAbsolutePath(result))
    {
        string cwd;
        if (IceInternal::getcwd(cwd) == 0)
        {
            result = cwd + '/' + result;
        }
    }

    result = normalizePath(result);

#ifdef _WIN32
    return result;
#else

    string::size_type beg = 0;
    string::size_type next;
    do
    {
        string subpath;
        next = result.find('/', beg + 1);
        if (next == string::npos)
        {
            subpath = result;
        }
        else
        {
            subpath = result.substr(0, next);
        }

        char buf[PATH_MAX + 1];
        int len = static_cast<int>(readlink(subpath.c_str(), buf, sizeof(buf) - 1));
        if (len > 0)
        {
            buf[len] = '\0';
            string linkpath = buf;
            if (!IceInternal::isAbsolutePath(linkpath)) // Path relative to the location of the link
            {
                string::size_type pos = subpath.rfind('/');
                assert(pos != string::npos);
                linkpath = subpath.substr(0, pos + 1) + linkpath;
            }
            result = normalizePath(linkpath) + (next != string::npos ? result.substr(next) : string());
            beg = 0;
            next = 0;
        }
        else
        {
            beg = next;
        }
    } while (next != string::npos);
    return result;
#endif
}

string
Slice::changeInclude(const string& p, const vector<string>& includePaths)
{
    string path = normalizePath(p);
    //
    // Compare each include path against the included file and select
    // the path that produces the shortest relative filename.
    //
    string result = path;
    vector<string> paths;
    paths.push_back(path);
    //
    // if path is not a canonical path we also test with its canonical
    // path
    //
    string canonicalPath = fullPath(path);
    if (canonicalPath != path)
    {
        paths.push_back(canonicalPath);
    }

    for (const auto& i : paths)
    {
        for (const auto& includePath : includePaths)
        {
            // The prefix test needs a path boundary, or "/a/b" would cover a file under "/a/bc".
            if (i.length() > includePath.length() + 1 && i[includePath.length()] == '/' &&
                i.compare(0, includePath.length(), includePath) == 0)
            {
                string s = i.substr(includePath.length() + 1); // + 1 for the '/'
                if (s.size() < result.size())
                {
                    result = s;
                }
            }
        }

        //
        // If the path has been already shortened no need to test
        // with canonical path.
        //
        if (result != path)
        {
            break;
        }
    }

    return removeExtension(normalizePath(result));
}

string
Slice::removeExtension(const string& path)
{
    string result = path;
    string::size_type pos;
    if ((pos = result.rfind('.')) != string::npos)
    {
        result.erase(pos);
    }
    return result;
}

string
Slice::baseName(const string& path)
{
    string baseName = path;
    string::size_type pos = baseName.find_last_of("/\\");
    if (pos != string::npos)
    {
        baseName.erase(0, pos + 1);
    }
    return baseName;
}

string
Slice::dirName(const string& path)
{
    string::size_type pos = path.find_last_of("/\\");
    if (pos == string::npos)
    {
        // If there is no slash, return the current directory.
        return ".";
    }
    else if (pos == 0)
    {
        // If the last slash is the first character, return the root directory.
        return "/";
    }
    else
    {
        // Otherwise, return the directory part of the path.
        return path.substr(0, pos);
    }
}

string
Slice::toPascalCase(const string& s)
{
    string result;
    result.reserve(s.size());
    bool capitalizeNext = true;
    for (char c : s)
    {
        if (c == '_')
        {
            capitalizeNext = true;
            // and consume this underscore
        }
        else if (capitalizeNext)
        {
            result += static_cast<char>(toupper(static_cast<unsigned char>(c)));
            capitalizeNext = false;
        }
        else
        {
            result += c;
        }
    }
    return result;
}

string
Slice::toCamelCase(const string& s)
{
    string result = toPascalCase(s);
    if (!result.empty())
    {
        result[0] = static_cast<char>(tolower(static_cast<unsigned char>(result[0])));
    }
    return result;
}

namespace
{
    // Writes a diagnostic to standard error, in the form the parser or mcpp writes it.
    void writeDiagnostic(const Diagnostic& diagnostic)
    {
        const SourceSpan& span = diagnostic.span;
        if (!span.filename.empty())
        {
            consoleErr << span.filename;
            if (span.firstLine != 0)
            {
                consoleErr << ':' << span.firstLine;
            }
            consoleErr << ": ";
        }

        switch (diagnostic.severity)
        {
            case Diagnostic::Severity::Error:
                break;
            case Diagnostic::Severity::Warning:
                consoleErr << "warning: ";
                break;
            case Diagnostic::Severity::PreprocessorError:
                consoleErr << "error: ";
                break;
            case Diagnostic::Severity::PreprocessorFatalError:
                consoleErr << "fatal error: ";
                break;
        }
        consoleErr << diagnostic.message;
        if (!diagnostic.trailer.empty())
        {
            consoleErr << '\n' << diagnostic.trailer;
        }
        consoleErr << endl;
    }

    function<void(const Diagnostic&)> diagnosticHandler = writeDiagnostic;

    // Parses a message of mcpp's error output into a diagnostic, or returns nullopt when the message isn't one.
    optional<Diagnostic> parseMcppDiagnostic(string_view message)
    {
        size_t newline = message.find('\n');
        string_view text = message.substr(0, newline);
        string trailer;
        if (newline != string_view::npos)
        {
            trailer = message.substr(newline + 1);
        }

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
            severity = Diagnostic::Severity::PreprocessorError;
            rest.remove_prefix(errorPrefix.size());
        }
        else if (rest.substr(0, fatalErrorPrefix.size()) == fatalErrorPrefix)
        {
            severity = Diagnostic::Severity::PreprocessorFatalError;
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
            string{rest},
            std::move(trailer)};
    }
}

void
Slice::setDiagnosticHandler(function<void(const Diagnostic&)> handler)
{
    if (handler)
    {
        diagnosticHandler = std::move(handler);
    }
    else
    {
        diagnosticHandler = writeDiagnostic;
    }
}

void
Slice::emitError(const SourceSpan& span, string_view message)
{
    diagnosticHandler({Diagnostic::Severity::Error, span, string{message}, {}});
}

void
Slice::emitWarning(const SourceSpan& span, string_view message)
{
    diagnosticHandler({Diagnostic::Severity::Warning, span, string{message}, {}});
}

void
Slice::emitMcppMessage(string_view message)
{
    if (auto diagnostic = parseMcppDiagnostic(message))
    {
        diagnosticHandler(*diagnostic);
    }
    else
    {
        consoleErr << message << endl;
    }
}

vector<string>
Slice::splitMcppMessages(const string& message)
{
    vector<string> messages;
    bool filtered = false;
    string::size_type start = 0;
    string::size_type end;
    while ((end = message.find('\n', start)) != string::npos)
    {
        string_view line{message.data() + start, end - start};
        start = end + 1;

        // mcpp indents the lines that follow each diagnostic, such as the offending source line and the include chain.
        // An #error diagnostic also has an empty line, since the #error text ends with its own newline.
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

void
Slice::printGeneratedHeader(IceInternal::Output& out, string_view path, string_view commentStyle)
{
    // Get only the file name part of the given path.
    size_t pos = path.find_last_of("/\\");
    if (string::npos != pos)
    {
        path = path.substr(pos + 1);
    }

    out << nl << commentStyle << " <auto-generated>Generated from Slice file '" << path << "'.</auto-generated>";
}

#ifdef _WIN32
vector<string>
Slice::argvToArgs(int argc, wchar_t* argv[])
{
    vector<string> args;
    for (int i = 0; i < argc; i++)
    {
        args.push_back(Ice::wstringToString(argv[i]));
    }
    return args;
}
#else
vector<string>
Slice::argvToArgs(int argc, char* argv[])
{
    vector<string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; i++)
    {
        args.emplace_back(argv[i]);
    }
    return args;
}
#endif

//
// Split a scoped name into its components and return the components as a list of (unscoped) identifiers.
//
vector<string>
Slice::splitScopedName(const string& scoped)
{
    assert(scoped.compare(0, 2, "::") == 0); // must be a fully-scoped identifier
    assert(scoped.back() != ':');            // must end with an identifier (not just "::")

    vector<string> ids;
    string::size_type next = 2; // skip the leading "::"
    string::size_type pos;
    while ((pos = scoped.find("::", next)) != string::npos)
    {
        ids.push_back(scoped.substr(next, pos - next));
        next = pos + 2;
    }
    ids.push_back(scoped.substr(next));

    return ids;
}

string
Slice::getArticleFor(const string& s)
{
    static const string vowels = "aAeEiIoOuU";
    return (vowels.find_first_of(s[0]) != string::npos) ? "an" : "a";
}

string
Slice::pluralKindOf(const ContainedPtr& p)
{
    string kindOf = p->kindOf();
    if (kindOf == "class")
    {
        return "classes";
    }
    else if (kindOf == "dictionary")
    {
        return "dictionaries";
    }
    else
    {
        return kindOf + 's';
    }
}

bool
Slice::isProxyType(const TypePtr& type)
{
    if (auto builtin = dynamic_pointer_cast<Builtin>(type))
    {
        return builtin->kind() == Builtin::KindObjectProxy;
    }
    else if (dynamic_pointer_cast<InterfaceDecl>(type))
    {
        return true;
    }
    return false;
}

bool
Slice::isFirstElement(const ContainedPtr& p)
{
    return p == p->container()->contents().front();
}

string
Slice::getFirstSentence(const StringList& lines)
{
    // Extract the first sentence.
    ostringstream ostr;
    for (auto i = lines.begin(); i != lines.end(); ++i)
    {
        const string ws = " \t";

        if (i->empty())
        {
            break;
        }
        if (i != lines.begin() && i->find_first_not_of(ws) == 0)
        {
            ostr << " ";
        }
        string::size_type pos = i->find('.');
        if (pos == string::npos)
        {
            ostr << *i;
        }
        else if (pos == i->size() - 1)
        {
            ostr << *i;
            break;
        }
        else
        {
            // Assume a period followed by whitespace indicates the end of the sentence.
            while (pos != string::npos)
            {
                if (ws.find((*i)[pos + 1]) != string::npos)
                {
                    break;
                }
                pos = i->find('.', pos + 1);
            }
            if (pos != string::npos)
            {
                ostr << i->substr(0, pos + 1);
                break;
            }
            else
            {
                ostr << *i;
            }
        }
    }

    return ostr.str();
}

string
Slice::getEscapedParamName(const ParameterList& params, string_view param)
{
    for (const auto& p : params)
    {
        if (p->mappedName() == param)
        {
            return string{param} + "_"; // stop after adding a trailing underscore
        }
    }
    return string{param};
}

string
Slice::getTypeScopedName(const TypePtr& type)
{
    if (auto builtin = dynamic_pointer_cast<Builtin>(type))
    {
        return builtin->kindAsString();
    }
    else
    {
        // a type is either built-in or contained
        auto contained = dynamic_pointer_cast<Contained>(type);
        assert(contained);
        return contained->scoped();
    }
}

string
Slice::relativePath(const string& path1, const string& path2)
{
    vector<string> tokens1;
    vector<string> tokens2;

    splitString(path1, "/\\", tokens1);
    splitString(path2, "/\\", tokens2);

    string f1 = tokens1.back();

    tokens1.pop_back();

    auto i1 = tokens1.begin();
    auto i2 = tokens2.begin();

    while (i1 != tokens1.end() && i2 != tokens2.end() && *i1 == *i2)
    {
        i1++;
        i2++;
    }

    //
    // Different volumes, relative path not possible.
    //
    if (i1 == tokens1.begin() && i2 == tokens2.begin())
    {
        return path1;
    }

    string newPath;
    if (i2 == tokens2.end())
    {
        newPath += "./";
        for (; i1 != tokens1.end(); ++i1)
        {
            newPath += *i1 + "/";
        }
    }
    else
    {
        for (vector<string>::difference_type i = tokens2.end() - i2; i > 0; i--)
        {
            newPath += "../";
        }

        for (; i1 != tokens1.end(); ++i1)
        {
            newPath += *i1 + "/";
        }
    }
    newPath += f1;

    return newPath;
}

string
Slice::escapeXMLAttribute(string_view name)
{
    ostringstream os;
    for (char c : name)
    {
        switch (c)
        {
            case '&':
                os << "&amp;";
                break;
            case '<':
                os << "&lt;";
                break;
            case '>':
                os << "&gt;";
                break;
            case '"':
                os << "&quot;";
                break;
            // An XML parser replaces a literal tab, line feed or carriage return in an attribute value by a
            // space. Character references survive this normalization.
            case '\t':
                os << "&#x9;";
                break;
            case '\n':
                os << "&#xA;";
                break;
            case '\r':
                os << "&#xD;";
                break;
            default:
                os << c;
                break;
        }
    }
    return os.str();
}

void
Slice::DependencyGenerator::addDependenciesFor(const UnitPtr& unit)
{
    _dependencyMap[unit->topLevelFile()] = unit->allFiles();
}

void
Slice::DependencyGenerator::addMakefileRule(const string& source, const string& target)
{
    _makefileRules.emplace_back(source, target);
}

void
Slice::DependencyGenerator::writeMakefileDependencies(const string& dependFile)
{
    ostringstream os;
    for (const auto& [source, target] : _makefileRules)
    {
        os << escapeMakefilePath(target) << ":";
        for (const auto& dependency : _dependencyMap[source])
        {
            os << " \\" << endl << " " << escapeMakefilePath(dependency);
        }
        os << endl;
    }
    writeDependencies(os.str(), dependFile);
}

void
Slice::DependencyGenerator::writeXMLDependencies(const string& dependFile)
{
    ostringstream os;
    os << R"(<?xml version="1.0" encoding="UTF-8"?>)";
    os << endl << "<dependencies>";
    for (auto [_, dependencies] : _dependencyMap)
    {
        string source = dependencies.front();
        dependencies.pop_front();
        os << endl << "  <source name=\"" << escapeXMLAttribute(source) << "\">";
        for (const auto& dependency : dependencies)
        {
            os << endl << "    <dependsOn name=\"" << escapeXMLAttribute(dependency) << "\" />";
        }
        os << endl << "  </source>";
    }
    os << endl << "</dependencies>";
    writeDependencies(os.str(), dependFile);
}

void
Slice::DependencyGenerator::writeJSONDependencies(const string& dependFile)
{
    ostringstream os;
    os << "{";
    bool firstSource = true;
    for (auto [_, dependencies] : _dependencyMap)
    {
        string source = dependencies.front();
        dependencies.pop_front();
        os << (firstSource ? "" : ",") << endl << "  " << toJSONString(source) << " : [";
        firstSource = false;

        bool firstDependency = true;
        for (const auto& dependency : dependencies)
        {
            os << (firstDependency ? "" : ",") << endl << "    " << toJSONString(dependency);
            firstDependency = false;
        }
        os << endl << "  ]";
    }
    os << endl << "}";
    writeDependencies(os.str(), dependFile);
}

void
Slice::createPackagePath(const string& packagePath, const string& outputPath)
{
    vector<string> packageParts;
    IceInternal::splitString(string_view{packagePath}, "/", packageParts);
    assert(!packageParts.empty());

    string newPackagePath = (outputPath.empty() ? "" : outputPath + "/");
    for (const auto& part : packageParts)
    {
        newPackagePath += part;
        int err = IceInternal::mkdir(newPackagePath, 0777);
        if (err == 0)
        {
            FileTracker::instance()->addDirectory(newPackagePath);
        }
        else if (errno == EEXIST && IceInternal::directoryExists(newPackagePath))
        {
            // If the Slice compiler is run concurrently, it's possible that another instance of it has already
            // created the directory.
        }
        else
        {
            ostringstream os;
            os << "cannot create directory '" << newPackagePath << "': " << IceInternal::lastErrorToString();
            throw FileException(os.str());
        }
        newPackagePath += '/';
    }
}
