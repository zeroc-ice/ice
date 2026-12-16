// Copyright (c) ZeroC, Inc.

#include "Parser.h"
#include "../Ice/FileUtil.h"
#include "DeprecationReporter.h"
#include "DocCommentParser.h"
#include "Ice/StringUtil.h"
#include "Util.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <iterator>

using namespace std;
using namespace Slice;

bool
Slice::containedCompare(const ContainedPtr& lhs, const ContainedPtr& rhs)
{
    return lhs->scoped() < rhs->scoped();
}

bool
Slice::containedEqual(const ContainedPtr& lhs, const ContainedPtr& rhs)
{
    return lhs->scoped() == rhs->scoped();
}

// NOTE: It is important that this list is kept in alphabetical order!
constexpr string_view languages[] = {"cpp", "cs", "java", "js", "matlab", "php", "python", "ruby", "swift"};

// Forward declare things from Bison and Flex the parser can use.
extern int slice_parse();
extern int slice_lineno;
extern FILE* slice_in;
extern int slice_debug;
extern int slice__flex_debug; // NOLINT(cert-dcl37-c,cert-dcl51-cpp)

//
// Operation attributes
//
// read + supports must be 0 (the default)
//

namespace
{
    DataMemberList filterOrderedOptionalDataMembers(const DataMemberList& members)
    {
        DataMemberList result;
        copy_if(members.begin(), members.end(), back_inserter(result), [](const auto& p) { return p->isOptional(); });
        result.sort(compareTag<DataMemberPtr>);
        return result;
    }

    bool isMutableAfterReturnType(const TypePtr& type)
    {
        // Returns true if the type contains data types which can be referenced by user code and mutated after a
        // dispatch returns.

        if (type->isClassType())
        {
            return true;
        }

        if (dynamic_pointer_cast<Sequence>(type) || dynamic_pointer_cast<Dictionary>(type))
        {
            return true;
        }

        if (dynamic_pointer_cast<Struct>(type))
        {
            return true;
        }

        return false;
    }

    /// Reports any naming conflicts between @p name and @p definitions.
    /// This should only be called for Slice elements that are _not_ defined at module scope.
    /// For example, this is fine to use for operations, enumerators, data members, and parameters.
    /// For elements that are defined directly within modules, `findContents` must be used instead.
    /// @param name The name to check for conflicts.
    /// @param kind The kind of element that we're checking (only used for error messages).
    /// @param definitions A list of definitions to check @p name against.
    /// @return @c false if there are no name conflicts, @c true otherwise.
    bool doesNameConflict(string_view name, const SourceSpan& span, string_view kind, const ContainedList& definitions)
    {
        const string lowerName = IceInternal::toLower(name);
        const auto match = std::find_if(
            definitions.begin(),
            definitions.end(),
            [&](const auto& p) { return lowerName == IceInternal::toLower(p->name()); });
        if (match == definitions.end())
        {
            return false;
        }

        if ((*match)->name() != name)
        {
            ostringstream os;
            os << kind << " '" << name << "' differs only in capitalization from " << (*match)->kindOf() << " '"
               << (*match)->name() << "'";
            currentUnit->error(span, os.str());
        }
        else
        {
            ostringstream os;
            os << "redefinition of " << (*match)->kindOf() << " '" << name << "'";
            currentUnit->error(span, os.str());
        }
        return true;
    }

    /// Checks an identifier for illegal syntax and reports any errors that are present.
    bool reportIllegalSuffixOrUnderscore(const string& identifier, const SourceSpan& span)
    {
        // check whether the identifier is scoped
        size_t scopeIndex = identifier.rfind("::");
        bool isScoped = scopeIndex != string::npos;
        string name;
        if (isScoped)
        {
            name = identifier.substr(scopeIndex + 2); // Only check the unscoped identifier for syntax
        }
        else
        {
            name = identifier;
        }

        assert(!name.empty());
        bool isValid = true;

        // check the identifier for reserved suffixes
        static const string suffixBlacklist[] = {"Helper", "Prx", "Ptr"};
        for (const auto& i : suffixBlacklist)
        {
            if (name.find(i, name.size() - i.size()) != string::npos)
            {
                currentUnit->error(span, "illegal identifier '" + name + "': '" + i + "' suffix is reserved");
                isValid = false;
                break;
            }
        }

        // check the identifier for illegal underscores
        size_t index = name.find('_');
        if (index == 0)
        {
            currentUnit->error(span, "illegal leading underscore in identifier '" + name + "'");
            isValid = false;
        }
        else if (name.rfind('_') == (name.size() - 1))
        {
            currentUnit->error(span, "illegal trailing underscore in identifier '" + name + "'");
            isValid = false;
        }
        else if (name.find("__") != string::npos)
        {
            currentUnit->error(span, "illegal double underscore in identifier '" + name + "'");
            isValid = false;
        }

        return isValid;
    }
}

namespace Slice
{
    Unit* currentUnit;
}

// ----------------------------------------------------------------------
// Metadata
// ----------------------------------------------------------------------

Slice::Metadata::Metadata(string rawMetadata, SourceSpan span) : _span(std::move(span))
{
    size_t splitPos = string::npos;

    size_t firstColonPos = rawMetadata.find(':');
    if (firstColonPos != string::npos)
    {
        // Check if the metadata starts with a language prefix.
        string prefix = rawMetadata.substr(0, firstColonPos);
        bool hasLangPrefix = binary_search(&languages[0], &languages[sizeof(languages) / sizeof(*languages)], prefix);
        if (hasLangPrefix)
        {
            // If the metadata does start with a language prefix, we need to check for a 2nd ':' separator then.
            // If one isn't present (i.e. the metadata only contains 1 ':' separator), then there are no arguments.
            // If one is present, then that's the boundary between directive and arguments.
            splitPos = rawMetadata.find(':', firstColonPos + 1);
        }
        else
        {
            // If the metadata doesn't start with a language prefix, then everything after the first ':' are arguments.
            splitPos = firstColonPos;
        }
    }

    // Split the metadata into a 'directive' substring and an 'arguments' substring if necessary.
    if (splitPos != string::npos)
    {
        _directive = rawMetadata.substr(0, splitPos);
        _arguments = rawMetadata.substr(splitPos + 1);
    }
    else
    {
        _directive = std::move(rawMetadata);
        _arguments = "";
    }
}

const string&
Slice::Metadata::directive() const
{
    return _directive;
}

const string&
Slice::Metadata::arguments() const
{
    return _arguments;
}

const SourceSpan&
Slice::Metadata::span() const
{
    return _span;
}

// ----------------------------------------------------------------------
// DefinitionContext
// ----------------------------------------------------------------------

Slice::DefinitionContext::DefinitionContext(int includeLevel) : _includeLevel(includeLevel) {}

const string&
Slice::DefinitionContext::filename() const
{
    return _filename;
}

const string&
Slice::DefinitionContext::resolvedFilename() const
{
    return _resolvedFilename;
}

int
Slice::DefinitionContext::includeLevel() const
{
    return _includeLevel;
}

bool
Slice::DefinitionContext::seenDefinition() const
{
    return _seenDefinition;
}

void
Slice::DefinitionContext::setFilename(string filename, string resolvedFilename)
{
    _filename = std::move(filename);
    _resolvedFilename = std::move(resolvedFilename);
}

void
Slice::DefinitionContext::setSeenDefinition()
{
    _seenDefinition = true;
}

const MetadataList&
Slice::DefinitionContext::getMetadata() const
{
    return _metadata;
}

void
Slice::DefinitionContext::setMetadata(MetadataList metadata)
{
    _metadata = std::move(metadata);
    initSuppressedWarnings();
}

void
Slice::DefinitionContext::appendMetadata(MetadataList metadata)
{
    _metadata.splice(_metadata.end(), std::move(metadata));
    initSuppressedWarnings();
}

bool
Slice::DefinitionContext::hasMetadata(string_view directive) const
{
    for (const auto& p : getMetadata())
    {
        if (p->directive() == directive)
        {
            return true;
        }
    }
    return false;
}

optional<string>
Slice::DefinitionContext::getMetadataArgs(string_view directive) const
{
    for (const auto& p : getMetadata())
    {
        if (p->directive() == directive)
        {
            return p->arguments();
        }
    }
    return nullopt;
}

bool
Slice::DefinitionContext::isSuppressed(WarningCategory category) const
{
    return _suppressedWarnings.find(category) != _suppressedWarnings.end() ||
           _suppressedWarnings.find(All) != _suppressedWarnings.end();
}

void
Slice::DefinitionContext::initSuppressedWarnings()
{
    _suppressedWarnings.clear();
    for (const auto& metadata : getMetadata())
    {
        if (metadata->directive() != "suppress-warning")
        {
            continue;
        }

        string_view category = metadata->arguments();
        if (category.empty())
        {
            _suppressedWarnings.insert(All);
        }
        else
        {
            vector<string> result;
            IceInternal::splitString(category, ",", result);
            for (const auto& p : result)
            {
                string s = IceInternal::trim(p);
                if (s == "all")
                {
                    _suppressedWarnings.insert(All);
                }
                else if (s == "deprecated")
                {
                    _suppressedWarnings.insert(Deprecated);
                }
                else if (s == "invalid-comment")
                {
                    _suppressedWarnings.insert(InvalidComment);
                }
            }
        }
    }
}

// ----------------------------------------------------------------------
// DocComment
// ----------------------------------------------------------------------

optional<DocComment>
Slice::DocComment::createUnparsed(const string& rawDocComment)
{
    // Split the comment into separate lines, and remove any trailing whitespace from each line.
    StringList lines;
    string::size_type pos = 0;
    string::size_type nextPos;
    while ((nextPos = rawDocComment.find_first_of('\n', pos)) != string::npos)
    {
        lines.push_back(IceInternal::trim(rawDocComment.substr(pos, nextPos - pos)));
        pos = nextPos + 1; // Skip the '\n' character.
    }
    lines.push_back(IceInternal::trim(rawDocComment.substr(pos)));

    // Remove empty trailing lines.
    while (!lines.empty() && lines.back().empty())
    {
        lines.pop_back();
    }

    if (lines.empty())
    {
        return nullopt;
    }
    else
    {
        DocComment comment;
        comment._rawDocCommentLines = std::move(lines);
        return comment;
    }
}

bool
Slice::DocComment::isDeprecated() const
{
    return _isDeprecated;
}

const StringList&
Slice::DocComment::deprecated() const
{
    return _deprecated;
}

const StringList&
Slice::DocComment::overview() const
{
    return _overview;
}

const StringList&
Slice::DocComment::remarks() const
{
    return _remarks;
}

const StringList&
Slice::DocComment::seeAlso() const
{
    return _seeAlso;
}

const StringList&
Slice::DocComment::returns() const
{
    return _returns;
}

const map<string, StringList>&
Slice::DocComment::parameters() const
{
    return _parameters;
}

const map<string, StringList>&
Slice::DocComment::exceptions() const
{
    return _exceptions;
}

// ----------------------------------------------------------------------
// Type
// ----------------------------------------------------------------------

bool
Slice::Type::isClassType() const
{
    return false;
}

bool
Slice::Type::usesClasses() const
{
    return isClassType();
}

// ----------------------------------------------------------------------
// Builtin
// ----------------------------------------------------------------------

void
Slice::Builtin::destroy()
{
    // We keep a pointer to the Unit that created this builtin.
    // And that Unit has a pointer to this builtin in its `contents`.
    _unit = nullptr;
}

UnitPtr
Slice::Builtin::unit() const
{
    return _unit;
}

bool
Slice::Builtin::isClassType() const
{
    return _kind == KindValue;
}

size_t
Slice::Builtin::minWireSize() const
{
    switch (_kind)
    {
        case KindBool:
            return 1;
        case KindByte:
            return 1;
        case KindShort:
            return 2;
        case KindInt:
            return 4;
        case KindLong:
            return 8;
        case KindFloat:
            return 4;
        case KindDouble:
            return 8;
        case KindString:
            return 1; // at least one byte for an empty string.
        case KindObjectProxy:
            return 2; // at least an empty identity for a nil proxy, that is, 2 bytes.
        case KindValue:
            return 1; // at least one byte (to marshal an index instead of an instance).
        default:
            // TODO remove after converting `kind` to an `enum class`.
            throw logic_error("no min wire size");
    }
}

string
Slice::Builtin::getOptionalFormat() const
{
    switch (_kind)
    {
        case KindBool:
        case KindByte:
            return "F1";
        case KindShort:
            return "F2";
        case KindInt:
        case KindFloat:
            return "F4";
        case KindLong:
        case KindDouble:
            return "F8";
        case KindString:
            return "VSize";
        case KindObjectProxy:
            return "FSize";
        default:
            throw logic_error("called 'getOptionalFormat' on a Value type");
    }
}

bool
Slice::Builtin::isVariableLength() const
{
    switch (_kind)
    {
        case KindString:
        case KindObjectProxy:
        case KindValue:
            return true;
        default:
            return false;
    }
}

bool
Slice::Builtin::isNumericType() const
{
    switch (_kind)
    {
        case KindByte:
        case KindShort:
        case KindInt:
        case KindLong:
        case KindFloat:
        case KindDouble:
            return true;
        default:
            return false;
    }
}

bool
Slice::Builtin::isIntegralType() const
{
    switch (_kind)
    {
        case KindByte:
        case KindShort:
        case KindInt:
        case KindLong:
            return true;
        default:
            return false;
    }
}

Builtin::Kind
Slice::Builtin::kind() const
{
    return _kind;
}

string
Slice::Builtin::kindAsString() const
{
    return builtinTable[_kind];
}

optional<Builtin::Kind>
Slice::Builtin::kindFromString(string_view str)
{
    // Object is an alias for Value that we don't put in the builtinTable.
    if (str == "Object")
    {
        return KindValue;
    }

    for (size_t i = 0; i < builtinTable.size(); i++)
    {
        if (str == builtinTable[i])
        {
            return static_cast<Kind>(i);
        }
    }
    return nullopt;
}

Slice::Builtin::Builtin(UnitPtr unit, Kind kind) : _kind(kind), _unit(std::move(unit)) {}

// ----------------------------------------------------------------------
// Contained
// ----------------------------------------------------------------------

ContainerPtr
Slice::Contained::container() const
{
    return _container;
}

bool
Slice::Contained::isTopLevel() const
{
    return dynamic_pointer_cast<Unit>(container()) != nullptr;
}

ModulePtr
Slice::Contained::getTopLevelModule() const
{
    if (auto parent = dynamic_pointer_cast<Contained>(container()))
    {
        return parent->getTopLevelModule();
    }
    // `Module` has its own implementation of this function. So reaching here means we hit an
    // element which is a top-level non-module. The parser will report an error for it, but
    // until we exit (at the end of parsing) this element will exist, and needs to be handled.
    return nullptr;
}

string
Slice::Contained::name() const
{
    return _name;
}

string
Slice::Contained::scoped() const
{
    return scope() + name();
}

string
Slice::Contained::scope() const
{
    string scoped;
    if (auto container = dynamic_pointer_cast<Contained>(_container))
    {
        scoped = container->scoped();
    }
    return scoped + "::";
}

string
Slice::Contained::mappedName() const
{
    return customMappedName().value_or(unit()->defaultMappedName(*this));
}

optional<string>
Slice::Contained::customMappedName() const
{
    return getMetadataArgs(unit()->languageName() + ":identifier");
}

string
Slice::Contained::mappedScoped(const string& separator, bool leading) const
{
    return mappedScope(separator, leading) + mappedName();
}

string
Slice::Contained::mappedScope(const string& separator, bool leading) const
{
    string scoped;
    if (auto container = dynamic_pointer_cast<Contained>(_container))
    {
        scoped = container->mappedScoped(separator, leading) + separator;
    }
    else if (leading)
    {
        scoped = separator;
    }
    return scoped;
}

const string&
Slice::Contained::file() const
{
    return _span.filename;
}

const SourceSpan&
Slice::Contained::span() const
{
    return _span;
}

const optional<DocComment>&
Slice::Contained::docComment() const
{
    return _docComment;
}

int
Slice::Contained::includeLevel() const
{
    return _includeLevel;
}

DefinitionContextPtr
Slice::Contained::definitionContext() const
{
    return _definitionContext;
}

UnitPtr
Slice::Contained::unit() const
{
    return _container->unit();
}

const MetadataList&
Slice::Contained::getMetadata() const
{
    return _metadata;
}

void
Slice::Contained::setMetadata(MetadataList metadata)
{
    _metadata = std::move(metadata);
}

void
Slice::Contained::appendMetadata(MetadataList metadata)
{
    _metadata.splice(_metadata.end(), std::move(metadata));
}

bool
Slice::Contained::hasMetadata(string_view directive) const
{
    for (const auto& p : getMetadata())
    {
        if (p->directive() == directive)
        {
            return true;
        }
    }
    return false;
}

optional<string>
Slice::Contained::getMetadataArgs(string_view directive) const
{
    for (const auto& p : getMetadata())
    {
        if (p->directive() == directive)
        {
            return p->arguments();
        }
    }
    return nullopt;
}

optional<FormatType>
Slice::Contained::parseFormatMetadata() const
{
    if (auto metadata = getMetadataArgs("format"))
    {
        const string& arg = *metadata;
        if (arg == "compact")
        {
            return CompactFormat;
        }
        else if (arg == "sliced")
        {
            return SlicedFormat;
        }
        else
        {
            // TODO: Allow "default" to be specified as a format value?
            assert(arg == "default");
        }
    }
    return nullopt;
}

bool
Slice::Contained::isDeprecated() const
{
    return (hasMetadata("deprecate") || hasMetadata("deprecated"));
}

optional<string>
Slice::Contained::getDeprecationReason() const
{
    // The compiler doesn't allow both 'deprecate' and 'deprecated' to be applied to the same element.
    // If both are present, 'deprecated' will be kept, and 'deprecate' will be thrown away.
    string reasonMessage;
    if (auto reason = getMetadataArgs("deprecate"))
    {
        reasonMessage = *reason;
    }
    if (auto reason = getMetadataArgs("deprecated"))
    {
        reasonMessage = *reason;
    }

    return (reasonMessage.empty()) ? nullopt : optional{reasonMessage};
}

Slice::Contained::Contained(const ContainerPtr& container, string name, SourceSpan span)
    : _container(container),
      _name(std::move(name)),
      _span(std::move(span))
{
    UnitPtr unit = container->unit();
    _docComment = DocComment::createUnparsed(unit->currentDocComment());
    _includeLevel = unit->currentIncludeLevel();
    _definitionContext = unit->currentDefinitionContext();
}

// ----------------------------------------------------------------------
// Container
// ----------------------------------------------------------------------

void
Slice::Container::destroyContents()
{
    // Container has pointers to all its contents (since it logically owns them).
    // But each Contained also keeps a pointer to its parent, creating a cycle.
    // We need to break this cycle.
    for (const auto& i : _contents)
    {
        i->destroy();
    }
    _contents.clear();
    _introducedMap.clear();
}

ModulePtr
Slice::Container::createModule(const string& name, const SourceSpan& span, bool nestedSyntax)
{
    ModulePtr q = make_shared<Module>(shared_from_this(), name, span, nestedSyntax);

    if (!name.empty())
    {
        if (thisScope() == "::")
        {
            unit()->addTopLevelModule(unit()->currentFile(), name);
        }

        bool hasConflictingIdentifier = false;
        ContainedList matches = unit()->findContents(thisScope() + name);
        matches.sort(containedCompare); // Modules can occur many times...
        matches.unique(containedEqual); // ... but we only want one instance of each.
        for (const auto& p : matches)
        {
            bool differsOnlyInCase = matches.front()->name() != name;
            if (ModulePtr module = dynamic_pointer_cast<Module>(p))
            {
                if (differsOnlyInCase) // Modules can be reopened only if they are capitalized correctly.
                {
                    ostringstream os;
                    os << "module '" << name << "' is capitalized inconsistently with its previous name: '"
                       << module->name() << "'";
                    unit()->error(span, os.str());
                    hasConflictingIdentifier = true;
                    break;
                }
            }
            else if (!differsOnlyInCase)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << matches.front()->name()
                   << "' as module";
                unit()->error(span, os.str());
                hasConflictingIdentifier = true;
                break;
            }
            else
            {
                ostringstream os;
                os << "module '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " name '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
                hasConflictingIdentifier = true;
                break;
            }
        }
        if (!hasConflictingIdentifier)
        {
            // If this module's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(q);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(q);
    return q;
}

ClassDefPtr
Slice::Container::createClassDef(
    const string& name,
    const SourceSpan& span,
    int32_t id,
    ContainedPtr idConstant,
    const SourceSpan& idConstantSpan,
    const ClassDefPtr& base,
    const SourceSpan& baseSpan)
{
    ContainedList matches = unit()->findContents(thisScope() + name);
    for (const auto& p : matches)
    {
        ClassDeclPtr decl = dynamic_pointer_cast<ClassDecl>(p);
        if (decl)
        {
            continue; // all good
        }

        bool differsOnlyInCase = matches.front()->name() != name;
        ClassDefPtr def = dynamic_pointer_cast<ClassDef>(p);
        if (def)
        {
            if (differsOnlyInCase)
            {
                ostringstream os;
                os << "class definition '" << name << "' is capitalized inconsistently with its previous name: '"
                   << def->name() << "'";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "redefinition of class '" << name << "'";
                unit()->error(span, os.str());
            }
        }
        else if (differsOnlyInCase)
        {
            ostringstream os;
            os << "class definition '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
               << " name '" << matches.front()->name() << "'";
            unit()->error(span, os.str());
        }
        else
        {
            const string kindOf = matches.front()->kindOf();
            ostringstream os;
            os << "class '" << name << "' was previously defined as " << getArticleFor(kindOf) << " " << kindOf;
            unit()->error(span, os.str());
        }
        return nullptr;
    }

    if (!reportIllegalSuffixOrUnderscore(name, span) || !checkForGlobalDefinition("classes", span))
    {
        return nullptr;
    }

    // Implicitly create a class declaration for each class definition.
    // This way the code generator can rely on always having a class declaration available for lookup.
    ClassDefPtr def = make_shared<
        ClassDef>(shared_from_this(), name, span, id, std::move(idConstant), idConstantSpan, base, baseSpan);
    ClassDeclPtr decl = createClassDecl(name, span);
    def->_declaration = decl;
    decl->_definition = def;

    // Patch forward declarations which may have been created in other openings of this class' module.
    for (const auto& q : matches)
    {
        dynamic_pointer_cast<ClassDecl>(q)->_definition = def;
    }

    unit()->addContent(def);
    _contents.push_back(def);
    return def;
}

ClassDeclPtr
Slice::Container::createClassDecl(const string& name, const SourceSpan& span)
{
    ContainedList matches = unit()->findContents(thisScope() + name);
    for (const auto& p : matches)
    {
        ClassDefPtr clDef = dynamic_pointer_cast<ClassDef>(p);
        if (clDef)
        {
            continue;
        }

        ClassDeclPtr clDecl = dynamic_pointer_cast<ClassDecl>(p);
        if (clDecl)
        {
            continue;
        }

        bool differsOnlyInCase = matches.front()->name() != name;
        if (differsOnlyInCase)
        {
            ostringstream os;
            os << "class declaration '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
               << " name '" << matches.front()->name() << "'";
            unit()->error(span, os.str());
        }
        else
        {
            const string kindOf = matches.front()->kindOf();
            ostringstream os;
            os << "class '" << name << "' was previously defined as " << getArticleFor(kindOf) << " " << kindOf;
            unit()->error(span, os.str());
        }
        return nullptr;
    }

    if (!reportIllegalSuffixOrUnderscore(name, span) || !checkForGlobalDefinition("classes", span))
    {
        return nullptr;
    }

    //
    // Multiple declarations are permissible. But if we do already
    // have a declaration for the class in this container, we don't
    // create another one.
    //
    for (const auto& q : _contents)
    {
        if (q->name() == name)
        {
            ClassDeclPtr decl = dynamic_pointer_cast<ClassDecl>(q);
            if (decl)
            {
                return decl;
            }
        }
    }

    ClassDeclPtr decl = make_shared<ClassDecl>(shared_from_this(), name, span);
    unit()->addContent(decl);
    _contents.push_back(decl);
    return decl;
}

InterfaceDefPtr
Slice::Container::createInterfaceDef(
    const string& name,
    const SourceSpan& span,
    const InterfaceList& bases,
    vector<SourceSpan> baseSpans)
{
    ContainedList matches = unit()->findContents(thisScope() + name);
    for (const auto& p : matches)
    {
        InterfaceDeclPtr decl = dynamic_pointer_cast<InterfaceDecl>(p);
        if (decl)
        {
            continue; // all good
        }

        bool differsOnlyInCase = matches.front()->name() != name;
        InterfaceDefPtr def = dynamic_pointer_cast<InterfaceDef>(p);
        if (def)
        {
            if (differsOnlyInCase)
            {
                ostringstream os;
                os << "interface definition '" << name << "' is capitalized inconsistently with its previous name: '"
                   << def->name() + "'";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "redefinition of interface '" << name << "'";
                unit()->error(span, os.str());
            }
        }
        else if (differsOnlyInCase)
        {
            ostringstream os;
            os << "interface definition '" << name << "' differs only in capitalization from "
               << matches.front()->kindOf() << " name '" << matches.front()->name() << "'";
            unit()->error(span, os.str());
        }
        else
        {
            const string kindOf = matches.front()->kindOf();
            ostringstream os;
            os << "interface '" << name << "' was previously defined as " << getArticleFor(kindOf) << " " << kindOf;
            unit()->error(span, os.str());
        }
        return nullptr;
    }

    if (!reportIllegalSuffixOrUnderscore(name, span) || !checkForGlobalDefinition("interfaces", span))
    {
        return nullptr;
    }

    InterfaceDecl::checkBasesAreLegal(name, span, bases, unit());

    // Implicitly create an interface declaration for each interface definition.
    // This way the code generator can rely on always having an interface declaration available for lookup.
    InterfaceDefPtr def = make_shared<InterfaceDef>(shared_from_this(), name, span, bases, std::move(baseSpans));
    InterfaceDeclPtr decl = createInterfaceDecl(name, span);
    def->_declaration = decl;
    decl->_definition = def;

    // Patch forward declarations which may have been created in other openings of this interface's module.
    for (const auto& q : matches)
    {
        dynamic_pointer_cast<InterfaceDecl>(q)->_definition = def;
    }

    unit()->addContent(def);
    _contents.push_back(def);
    return def;
}

InterfaceDeclPtr
Slice::Container::createInterfaceDecl(const string& name, const SourceSpan& span)
{
    ContainedList matches = unit()->findContents(thisScope() + name);
    for (const auto& p : matches)
    {
        InterfaceDefPtr interfaceDef = dynamic_pointer_cast<InterfaceDef>(p);
        if (interfaceDef)
        {
            continue;
        }

        InterfaceDeclPtr interfaceDecl = dynamic_pointer_cast<InterfaceDecl>(p);
        if (interfaceDecl)
        {
            continue;
        }

        bool differsOnlyInCase = matches.front()->name() != name;
        if (differsOnlyInCase)
        {
            ostringstream os;
            os << "interface declaration '" << name << "' differs only in capitalization from "
               << matches.front()->kindOf() << " name '" << matches.front()->name() << "'";
            unit()->error(span, os.str());
        }
        else
        {
            const string kindOf = matches.front()->kindOf();
            ostringstream os;
            os << "interface '" << name << "' was previously defined as " << getArticleFor(kindOf) << " " << kindOf;
            unit()->error(span, os.str());
        }
        return nullptr;
    }

    if (!reportIllegalSuffixOrUnderscore(name, span) || !checkForGlobalDefinition("interfaces", span))
    {
        return nullptr;
    }

    // Multiple declarations are permissible. But if we do already have a declaration for the interface in this
    // container, we don't create another one.
    for (const auto& q : _contents)
    {
        if (q->name() == name)
        {
            InterfaceDeclPtr decl = dynamic_pointer_cast<InterfaceDecl>(q);
            if (decl)
            {
                return decl;
            }
        }
    }

    InterfaceDeclPtr decl = make_shared<InterfaceDecl>(shared_from_this(), name, span);
    unit()->addContent(decl);
    _contents.push_back(decl);
    return decl;
}

ExceptionPtr
Slice::Container::createException(
    const string& name,
    const SourceSpan& span,
    const ExceptionPtr& base,
    const SourceSpan& baseSpan)
{
    ExceptionPtr p = make_shared<Exception>(shared_from_this(), name, span, base, baseSpan);

    checkForGlobalDefinition("exceptions", span);

    if (!name.empty())
    {
        ContainedList matches = unit()->findContents(thisScope() + name);
        if (!matches.empty())
        {
            if (matches.front()->name() == name)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << name << "' as exception";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "exception '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
            }
        }
        else
        {
            // If this exceptions's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(p);
    return p;
}

StructPtr
Slice::Container::createStruct(const string& name, const SourceSpan& span)
{
    StructPtr p = make_shared<Struct>(shared_from_this(), name, span);

    checkForGlobalDefinition("structs", span);

    if (!name.empty())
    {
        ContainedList matches = unit()->findContents(thisScope() + name);
        if (!matches.empty())
        {
            if (matches.front()->name() == name)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << name << "' as struct";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "struct '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
            }
        }
        else
        {
            // If this struct's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(p);
    return p;
}

SequencePtr
Slice::Container::createSequence(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    const SourceSpan& typeSpan,
    MetadataList metadata)
{
    SequencePtr p = make_shared<Sequence>(shared_from_this(), name, span, type, typeSpan, std::move(metadata));

    checkForGlobalDefinition("sequences", span);

    if (!name.empty())
    {
        ContainedList matches = unit()->findContents(thisScope() + name);
        if (!matches.empty())
        {
            if (matches.front()->name() == name)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << name << "' as sequence";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "sequence '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
            }
        }
        else
        {
            // If this sequence's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(p);
    return p;
}

DictionaryPtr
Slice::Container::createDictionary(
    const string& name,
    const SourceSpan& span,
    const TypePtr& keyType,
    const SourceSpan& keyTypeSpan,
    MetadataList keyMetadata,
    const TypePtr& valueType,
    const SourceSpan& valueTypeSpan,
    MetadataList valueMetadata)
{
    DictionaryPtr p = make_shared<Dictionary>(
        shared_from_this(),
        name,
        span,
        keyType,
        keyTypeSpan,
        std::move(keyMetadata),
        valueType,
        valueTypeSpan,
        std::move(valueMetadata));

    checkForGlobalDefinition("dictionaries", span);
    if (keyType && !Dictionary::isLegalKeyType(keyType))
    {
        unit()->error(span, "dictionary '" + name + "' uses an illegal key type");
    }

    if (!name.empty())
    {
        ContainedList matches = unit()->findContents(thisScope() + name);
        if (!matches.empty())
        {
            if (matches.front()->name() == name)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << name << "' as dictionary";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "dictionary '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
            }
        }
        else
        {
            // If this dictionary's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(p);
    return p;
}

EnumPtr
Slice::Container::createEnum(const string& name, const SourceSpan& span)
{
    EnumPtr p = make_shared<Enum>(shared_from_this(), name, span);

    checkForGlobalDefinition("enums", span);

    if (!name.empty())
    {
        ContainedList matches = unit()->findContents(thisScope() + name);
        if (!matches.empty())
        {
            if (matches.front()->name() == name)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << name << "' as enumeration";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "enumeration '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
            }
        }
        else
        {
            // If this enum's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(p);
    return p;
}

ConstPtr
Slice::Container::createConst(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    const SourceSpan& typeSpan,
    MetadataList metadata,
    const SyntaxTreeBasePtr& valueType,
    const string& valueString,
    const SourceSpan& valueSpan)
{
    SyntaxTreeBasePtr resolvedValueType = valueType;
    validateConstant(name, span, type, resolvedValueType, valueString, valueSpan, true);
    ConstPtr p = make_shared<Const>(
        shared_from_this(),
        name,
        span,
        type,
        typeSpan,
        std::move(metadata),
        resolvedValueType,
        valueString,
        valueSpan);

    checkForGlobalDefinition("constants", span);

    if (!name.empty())
    {
        ContainedList matches = unit()->findContents(thisScope() + name);
        if (!matches.empty())
        {
            if (matches.front()->name() == name)
            {
                ostringstream os;
                os << "redefinition of " << matches.front()->kindOf() << " '" << name << "' as constant";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "constant '" << name << "' differs only in capitalization from " << matches.front()->kindOf()
                   << " '" << matches.front()->name() << "'";
                unit()->error(span, os.str());
            }
        }
        else
        {
            // If this constant's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(p);
    return p;
}

TypePtr
Slice::Container::lookupType(const string& identifier, const SourceSpan& span)
{
    // Check for builtin type.
    auto kind = Builtin::kindFromString(identifier);
    if (kind)
    {
        return unit()->createBuiltin(*kind);
    }

    // Not a builtin type, try to look up a user-defined type.
    return lookupTypeNoBuiltin(identifier, &span);
}

TypePtr
Slice::Container::lookupTypeNoBuiltin(const string& identifier, const SourceSpan* errorSpan, bool ignoreUndefined)
{
    // Absolute scoped name?
    if (identifier.size() >= 2 && identifier[0] == ':')
    {
        return unit()->lookupTypeNoBuiltin(identifier.substr(2), errorSpan);
    }

    optional<TypePtr> resolvedType;
    bool typeError = false;
    vector<string> errors;

    ContainedList matches = unit()->findContents(thisScope() + identifier);
    for (const auto& p : matches)
    {
        if (dynamic_pointer_cast<InterfaceDef>(p) || dynamic_pointer_cast<ClassDef>(p))
        {
            continue; // Ignore interface and class definitions.
        }

        if (p->scoped() != (thisScope() + identifier))
        {
            ostringstream os;
            os << p->kindOf() << " name '" << identifier << "' is capitalized inconsistently with its previous name: '"
               << p->scoped() << "'";
            errors.push_back(os.str());
        }

        if (TypePtr type = dynamic_pointer_cast<Type>(p))
        {
            resolvedType = type;
        }
        else if (ExceptionPtr ex = dynamic_pointer_cast<Exception>(p))
        {
            resolvedType = nullptr;

            ostringstream os;
            os << "'" << identifier << "' is an exception, which cannot be used as a type";
            errors.push_back(os.str());
        }
        else
        {
            typeError = true;

            ostringstream os;
            os << "'" << identifier << "' is not a type";
            errors.push_back(os.str());
        }
        break;
    }

    if (!resolvedType.has_value())
    {
        ContainedPtr contained = dynamic_pointer_cast<Contained>(shared_from_this());
        if (contained)
        {
            TypePtr parent =
                contained->container()->lookupTypeNoBuiltin(identifier, errorSpan, typeError || ignoreUndefined);
            if (parent)
            {
                resolvedType = parent;
            }
        }
        else if (!typeError && !ignoreUndefined)
        {
            ostringstream os;
            os << "'" << identifier << "' is not defined";
            errors.push_back(os.str());
        }
    }

    // Do not emit errors if there was a type error but a match was found in a higher scope.
    if (errorSpan && (!typeError || !resolvedType.has_value()))
    {
        for (const auto& error : errors)
        {
            unit()->error(*errorSpan, error);
        }
    }

    return resolvedType.value_or(nullptr);
}

ContainedList
Slice::Container::lookupContained(const string& identifier, const SourceSpan* errorSpan)
{
    // Remove whitespace.
    string sc = identifier;
    string::size_type pos;
    while ((pos = sc.find_first_of(" \t\r\n")) != string::npos)
    {
        sc.erase(pos, 1);
    }

    // Absolute scoped name?
    if (sc.size() >= 2 && sc[0] == ':')
    {
        return unit()->lookupContained(sc.substr(2), errorSpan);
    }

    ContainedList matches = unit()->findContents(thisScope() + sc);
    ContainedList results;
    for (const auto& p : matches)
    {
        if (dynamic_pointer_cast<InterfaceDef>(p) || dynamic_pointer_cast<ClassDef>(p))
        {
            continue; // ignore definitions
        }

        results.push_back(p);

        if (errorSpan && p->scoped() != (thisScope() + sc))
        {
            ostringstream os;
            os << p->kindOf() << " name '" << identifier << "' is capitalized inconsistently with its previous name: '"
               << p->scoped() << "'";
            unit()->error(*errorSpan, os.str());
        }
    }

    if (results.empty())
    {
        ContainedPtr contained = dynamic_pointer_cast<Contained>(shared_from_this());
        if (!contained)
        {
            if (errorSpan)
            {
                ostringstream os;
                os << "'" << sc << "' is not defined";
                unit()->error(*errorSpan, os.str());
            }
            return {};
        }
        return contained->container()->lookupContained(sc, errorSpan);
    }
    else
    {
        return results;
    }
}

InterfaceDefPtr
Slice::Container::lookupInterfaceDef(const string& identifier, const SourceSpan& span)
{
    TypePtr resolvedType = lookupType(identifier, span);
    if (resolvedType)
    {
        if (auto interfaceDecl = dynamic_pointer_cast<InterfaceDecl>(resolvedType))
        {
            if (InterfaceDefPtr def = interfaceDecl->definition())
            {
                return def;
            }
            else
            {
                unit()->error(span, "'" + identifier + "' has been declared but not defined");
            }
        }
        else
        {
            unit()->error(span, "'" + identifier + "' is not an interface");
        }
    }

    // If we failed to find a valid interface with the specified name.
    return nullptr;
}

ExceptionPtr
Slice::Container::lookupException(const string& identifier, const SourceSpan* errorSpan)
{
    ContainedList contained = lookupContained(identifier, errorSpan);
    if (contained.empty())
    {
        return nullptr;
    }

    ExceptionList exceptions;
    for (const auto& p : contained)
    {
        ExceptionPtr ex = dynamic_pointer_cast<Exception>(p);
        if (!ex)
        {
            if (errorSpan)
            {
                ostringstream os;
                os << "'" << identifier << "' is not an exception";
                unit()->error(*errorSpan, os.str());
            }
            return nullptr;
        }
        exceptions.push_back(ex);
    }
    assert(exceptions.size() == 1);
    return exceptions.front();
}

ModuleList
Slice::Container::modules() const
{
    ModuleList result;
    for (const auto& p : _contents)
    {
        ModulePtr q = dynamic_pointer_cast<Module>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

InterfaceList
Slice::Container::interfaces() const
{
    InterfaceList result;
    for (const auto& p : _contents)
    {
        InterfaceDefPtr q = dynamic_pointer_cast<InterfaceDef>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

EnumList
Slice::Container::enums() const
{
    EnumList result;
    for (const auto& p : _contents)
    {
        EnumPtr q = dynamic_pointer_cast<Enum>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

EnumeratorList
Slice::Container::enumerators() const
{
    EnumeratorList result;
    for (const auto& p : _contents)
    {
        EnumeratorPtr q = dynamic_pointer_cast<Enumerator>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

// Find enumerators using the old unscoped enumerators lookup
EnumeratorList
Slice::Container::enumerators(const string& identifier) const
{
    EnumeratorList result;
    string::size_type lastColon = identifier.rfind(':');

    if (lastColon == string::npos)
    {
        // check all enclosing scopes
        ContainerPtr container = const_pointer_cast<Container>(shared_from_this());
        do
        {
            EnumList enums = container->enums();
            for (const auto& p : enums)
            {
                ContainedList cl = p->lookupContained(identifier, nullptr);
                if (!cl.empty())
                {
                    result.push_back(dynamic_pointer_cast<Enumerator>(cl.front()));
                }
            }

            ContainedPtr contained = dynamic_pointer_cast<Contained>(container);
            container = contained ? contained->container() : nullptr;
        } while (result.empty() && container);
    }
    else
    {
        // Find the referenced scope
        ContainerPtr container = const_pointer_cast<Container>(shared_from_this());
        string scope = identifier.substr(0, identifier.rfind("::"));
        ContainedList cl = container->lookupContained(scope, nullptr);
        if (!cl.empty())
        {
            container = dynamic_pointer_cast<Container>(cl.front());
            if (container)
            {
                EnumList enums = container->enums();
                string name = identifier.substr(lastColon + 1);
                for (const auto& p : enums)
                {
                    ContainedList cl2 = p->lookupContained(name, nullptr);
                    if (!cl2.empty())
                    {
                        result.push_back(dynamic_pointer_cast<Enumerator>(cl2.front()));
                    }
                }
            }
        }
    }

    return result;
}

ContainedList
Slice::Container::contents() const
{
    return _contents;
}

string
Slice::Container::thisScope() const
{
    string s;
    ContainedPtr contained = dynamic_pointer_cast<Contained>(const_pointer_cast<Container>(shared_from_this()));
    if (contained)
    {
        s = contained->scoped();
    }
    s += "::";
    return s;
}

void
Slice::Container::visitContents(ParserVisitor* visitor)
{
    for (const auto& p : _contents)
    {
        if (visitor->shouldVisitIncludedDefinitions() || p->includeLevel() == 0)
        {
            p->visit(visitor);
        }
    }
}

void
Slice::Container::checkHasChangedMeaning(const string& name, const SourceSpan& span, ContainedPtr namedThing)
{
    // If 'name' is empty or fully qualified, there's no risk of ambiguity, and so no need to check it.
    if (name.empty() || name[0] == ':')
    {
        return;
    }

    // Split off first component.
    string::size_type pos = name.find("::");
    string firstComponent = pos == string::npos ? name : name.substr(0, pos);

    // If we don't have a type, the thing that is introduced is the contained for the first component.
    if (namedThing == nullptr)
    {
        ContainedList cl = lookupContained(firstComponent, nullptr);
        if (cl.empty())
        {
            return; // Ignore types whose creation failed previously.
        }
        namedThing = cl.front();
    }
    else
    {
        // For each scope, get the container until we have the container for the first scope (which is the introduced
        // one).
        ContainerPtr c;
        bool first = true;
        while (pos != string::npos)
        {
            if (first)
            {
                c = namedThing->container();
            }
            else
            {
                ContainedPtr contained = dynamic_pointer_cast<Contained>(c);
                if (contained)
                {
                    c = contained->container();
                }
            }
            first = false;
            if (pos != string::npos)
            {
                pos = name.find("::", pos + 2);
            }
        }

        if (dynamic_pointer_cast<Contained>(c))
        {
            namedThing = dynamic_pointer_cast<Contained>(c);
        }
    }

    // Check if the first component is in the introduced map of this scope.
    auto it = _introducedMap.find(firstComponent);
    if (it == _introducedMap.end())
    {
        // We've just introduced the first component to the current scope.
        _introducedMap[firstComponent] = namedThing; // No, insert it
    }
    else
    {
        // If both identifiers resolve to the exact same element, then their meaning didn't change.
        if (it->second->scoped() == namedThing->scoped())
        {
            return;
        }

        // If the two identifiers resolve to different elements, but those elements are in the same container,
        // then the 'real' error is that the user redefined an element, not that an element changed meaning.
        // This error is reported elsewhere in the code, so nothing to do here.
        if (it->second->container() == namedThing->container())
        {
            return;
        }

        // We don't want to issue errors for data-members or parameters.
        // These elements always exist within a self-contained scope, the only way for them to "change meaning"
        // is to be redefined, which we already emit an error for elsewhere (see doesNameConflict).
        auto isInSelfContainedScope = [](const ContainedPtr& p)
        { return dynamic_pointer_cast<DataMember>(p) || dynamic_pointer_cast<Parameter>(p); };

        if (!isInSelfContainedScope(it->second) && !isInSelfContainedScope(namedThing))
        {
            unit()->error(span, "'" + firstComponent + "' has changed meaning");
        }
    }
}

bool
Slice::Container::checkForGlobalDefinition(const char* definitionKindPlural, const SourceSpan& span)
{
    if (dynamic_cast<Unit*>(this))
    {
        ostringstream os;
        os << definitionKindPlural << " can only be defined within a module";
        unit()->error(span, os.str());
        return false;
    }
    return true;
}

bool
Slice::Container::validateConstant(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    SyntaxTreeBasePtr& valueType,
    const string& valueString,
    const SourceSpan& valueSpan,
    bool isConstant)
{
    // Don't bother validating the constant if some other error prevented us from resolving its type.
    if (!type)
    {
        return true;
    }

    // isConstant indicates whether a constant or a data member (with a default value) is being defined.

    const string desc = isConstant ? "constant" : "data member";

    // If valueType is a ConstPtr, it means the constant or data member being defined refers to another constant.
    const ConstPtr constant = dynamic_pointer_cast<Const>(valueType);

    // First verify that it is legal to specify a constant or default value for the given type.
    BuiltinPtr b = dynamic_pointer_cast<Builtin>(type);
    EnumPtr e = dynamic_pointer_cast<Enum>(type);

    if (b)
    {
        if (b->usesClasses() || b->kind() == Builtin::KindObjectProxy)
        {
            if (isConstant)
            {
                ostringstream os;
                os << "constant '" << name << "' has illegal type: '" << b->kindAsString() << "'";
                unit()->error(span, os.str());
            }
            else
            {
                ostringstream os;
                os << "default value not allowed for data member '" << name << "' of type '" << b->kindAsString()
                   << "'";
                unit()->error(valueSpan, os.str());
            }
            return false;
        }
    }
    else if (!e)
    {
        if (isConstant)
        {
            ostringstream os;
            os << "constant '" << name << "' has illegal type";
            unit()->error(span, os.str());
        }
        else
        {
            ostringstream os;
            os << "default value not allowed for data member '" << name << "'";
            unit()->error(valueSpan, os.str());
        }
        return false;
    }

    // Next, verify that the type of the constant or data member is compatible with the given value.
    if (b)
    {
        BuiltinPtr lt;

        if (constant)
        {
            lt = dynamic_pointer_cast<Builtin>(constant->type());
        }
        else
        {
            lt = dynamic_pointer_cast<Builtin>(valueType);
        }

        if (lt)
        {
            bool ok = false;
            if (b->kind() == lt->kind())
            {
                ok = true;
            }
            else if (b->isIntegralType())
            {
                ok = lt->isIntegralType();
            }
            else if (b->isNumericType())
            {
                ok = lt->isNumericType();
            }

            if (!ok)
            {
                ostringstream os;
                os << "initializer of type '" << lt->kindAsString() << "' is incompatible with the type '"
                   << b->kindAsString() << "' of " << desc << " '" << name << "'";
                unit()->error(valueSpan, os.str());
                return false;
            }
        }
        else
        {
            ostringstream os;
            os << "type of initializer is incompatible with the type '" << b->kindAsString() << "' of " << desc << " '"
               << name << "'";
            unit()->error(valueSpan, os.str());
            return false;
        }

        switch (b->kind())
        {
            case Builtin::KindByte:
            {
                int64_t l = std::stoll(valueString, nullptr, 0);
                if (l < numeric_limits<uint8_t>::min() || l > numeric_limits<uint8_t>::max())
                {
                    ostringstream os;
                    os << "initializer '" << valueString << "' for " << desc << " '" << name
                       << "' out of range for type byte";
                    unit()->error(valueSpan, os.str());
                    return false;
                }
                break;
            }
            case Builtin::KindShort:
            {
                int64_t l = std::stoll(valueString, nullptr, 0);
                if (l < numeric_limits<int16_t>::min() || l > numeric_limits<int16_t>::max())
                {
                    ostringstream os;
                    os << "initializer '" << valueString << "' for " << desc << " '" << name
                       << "' out of range for type short";
                    unit()->error(valueSpan, os.str());
                    return false;
                }
                break;
            }
            case Builtin::KindInt:
            {
                int64_t l = std::stoll(valueString, nullptr, 0);
                if (l < numeric_limits<int32_t>::min() || l > numeric_limits<int32_t>::max())
                {
                    ostringstream os;
                    os << "initializer '" << valueString << "' for " + desc << " '" << name
                       << "' out of range for type int";
                    unit()->error(valueSpan, os.str());
                    return false;
                }
                break;
            }

            default:
            {
                break;
            }
        }
    }

    if (e)
    {
        if (constant)
        {
            EnumPtr ec = dynamic_pointer_cast<Enum>(constant->type());
            if (e != ec)
            {
                ostringstream os;
                os << "type of initializer is incompatible with the type of " << desc << " '" << name << "'";
                unit()->error(valueSpan, os.str());
                return false;
            }
        }
        else
        {
            if (valueType)
            {
                EnumeratorPtr lte = dynamic_pointer_cast<Enumerator>(valueType);

                if (!lte)
                {
                    ostringstream os;
                    os << "type of initializer is incompatible with the type of " << desc << " '" << name << "'";
                    unit()->error(valueSpan, os.str());
                    return false;
                }
                EnumeratorList elist = e->enumerators();
                if (find(elist.begin(), elist.end(), lte) == elist.end())
                {
                    ostringstream os;
                    os << "enumerator '" << valueString << "' is not defined in enumeration '" << e->scoped() << "'";
                    unit()->error(valueSpan, os.str());
                    return false;
                }
            }
            else
            {
                // Check if value designates an enumerator of e
                string newVal = valueString;
                string::size_type lastColon = valueString.rfind(':');
                if (lastColon != string::npos && lastColon + 1 < valueString.length())
                {
                    newVal =
                        valueString.substr(0, lastColon + 1) + e->name() + "::" + valueString.substr(lastColon + 1);
                }

                ContainedList clist = e->lookupContained(newVal, nullptr);
                if (clist.empty())
                {
                    ostringstream os;
                    os << "'" << valueString << "' does not designate an enumerator of '" << e->scoped() << "'";
                    unit()->error(valueSpan, os.str());
                    return false;
                }

                EnumeratorPtr lte = dynamic_pointer_cast<Enumerator>(clist.front());
                if (lte)
                {
                    valueType = lte;
                }
                else
                {
                    ostringstream os;
                    os << "type of initializer is incompatible with the type of " << desc << " '" << name << "'";
                    unit()->error(valueSpan, os.str());
                    return false;
                }
            }
        }
    }

    return true;
}

// ----------------------------------------------------------------------
// Module
// ----------------------------------------------------------------------

string
Slice::Module::kindOf() const
{
    return "module";
}

ModulePtr
Slice::Module::getTopLevelModule() const
{
    if (auto parent = dynamic_pointer_cast<Contained>(container()))
    {
        return parent->getTopLevelModule();
    }
    // Reaching here means that this module is at the top-level! We return it.
    return static_pointer_cast<Module>(const_pointer_cast<Container>(shared_from_this()));
}

void
Slice::Module::visit(ParserVisitor* visitor)
{
    auto self = static_pointer_cast<Module>(shared_from_this());
    if (visitor->visitModuleStart(self))
    {
        visitContents(visitor);
        visitor->visitModuleEnd(self);
    }
}

void
Slice::Module::destroy()
{
    destroyContents();
}

Slice::Module::Module(const ContainerPtr& container, const string& name, const SourceSpan& span, bool nestedSyntax)
    : Contained(container, name, span),
      usesNestedSyntax(nestedSyntax)
{
}

// ----------------------------------------------------------------------
// ClassDecl
// ----------------------------------------------------------------------

void
Slice::ClassDecl::destroy()
{
    _definition = nullptr;
}

ClassDefPtr
Slice::ClassDecl::definition() const
{
    return _definition;
}

bool
Slice::ClassDecl::isClassType() const
{
    return true;
}

size_t
Slice::ClassDecl::minWireSize() const
{
    return 1; // A class can be marshaled as an index, which uses the size encoding, which uses either 1 or 5 bytes.
}

string
Slice::ClassDecl::getOptionalFormat() const
{
    assert(false); // An optional class should never survive to the code-gen phase.
    return "Class";
}

bool
Slice::ClassDecl::isVariableLength() const
{
    return true;
}

string
Slice::ClassDecl::kindOf() const
{
    return "class";
}

void
Slice::ClassDecl::visit(ParserVisitor* visitor)
{
    visitor->visitClassDecl(shared_from_this());
}

Slice::ClassDecl::ClassDecl(const ContainerPtr& container, const string& name, const SourceSpan& span)
    : Contained(container, name, span)
{
}

// ----------------------------------------------------------------------
// ClassDef
// ----------------------------------------------------------------------

void
Slice::ClassDef::destroy()
{
    _declaration = nullptr;
    _base = nullptr;
    destroyContents();
}

DataMemberPtr
Slice::ClassDef::createDataMember(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    const SourceSpan& typeSpan,
    bool isOptional,
    int32_t tag,
    ContainedPtr tagConstant,
    const SourceSpan& tagConstantSpan,
    SyntaxTreeBasePtr defaultValueType,
    optional<string> defaultValueString,
    const SourceSpan& defaultValueSpan)
{
    if (defaultValueString)
    {
        // Validate the default value.
        if (!validateConstant(name, span, type, defaultValueType, *defaultValueString, defaultValueSpan, false))
        {
            // Create the data member anyway, just without the default value.
            defaultValueType = nullptr;
            defaultValueString = nullopt;
        }
    }

    DataMemberPtr member = make_shared<DataMember>(
        shared_from_this(),
        name,
        span,
        type,
        typeSpan,
        isOptional,
        tag,
        std::move(tagConstant),
        tagConstantSpan,
        std::move(defaultValueType),
        std::move(defaultValueString),
        defaultValueSpan);

    if (!name.empty())
    {
        if (!doesNameConflict(name, span, "data member", _contents))
        {
            // If this data member's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(member);
        }

        reportIllegalSuffixOrUnderscore(name, span);

        // Check whether any bases have defined something with the same name already.
        if (_base)
        {
            for (const auto& baseMember : _base->allDataMembers())
            {
                if (baseMember->name() == name)
                {
                    ostringstream os;
                    os << "data member '" << name << "' is already defined as a data member in a base class";
                    unit()->error(span, os.str());
                    break;
                }

                string baseName = IceInternal::toLower(baseMember->name());
                string newName = IceInternal::toLower(name);
                if (baseName == newName)
                {
                    ostringstream os;
                    os << "data member '" << name << "' differs only in capitalization from data member '"
                       << baseMember->name() << "', which is defined in a base class";
                    unit()->error(span, os.str());
                }
            }
        }
    }

    if (isOptional)
    {
        // Validate the tag.
        for (const auto& q : dataMembers())
        {
            if (q->isOptional() && tag == q->tag())
            {
                unit()->error(span, "tag for optional data member '" + name + "' is already in use");
                break;
            }
        }
    }

    _contents.push_back(member);
    return member;
}

ClassDeclPtr
Slice::ClassDef::declaration() const
{
    return _declaration;
}

ClassDefPtr
Slice::ClassDef::base() const
{
    return _base;
}

DataMemberList
Slice::ClassDef::dataMembers() const
{
    DataMemberList result;
    for (const auto& p : _contents)
    {
        DataMemberPtr q = dynamic_pointer_cast<DataMember>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

DataMemberList
Slice::ClassDef::orderedOptionalDataMembers() const
{
    return filterOrderedOptionalDataMembers(dataMembers());
}

// Return the data members of this class and its parent classes, in base-to-derived order.
DataMemberList
Slice::ClassDef::allDataMembers() const
{
    DataMemberList result;

    // Check if we have a base class. If so, recursively get the data members of the base(s).
    if (_base)
    {
        result = _base->allDataMembers();
    }

    // Append this class's data members.
    DataMemberList myMembers = dataMembers();
    result.splice(result.end(), myMembers);

    return result;
}

DataMemberList
Slice::ClassDef::classDataMembers() const
{
    DataMemberList result;
    for (const auto& p : _contents)
    {
        DataMemberPtr q = dynamic_pointer_cast<DataMember>(p);
        if (q && q->type()->isClassType())
        {
            result.push_back(q);
        }
    }
    return result;
}

string
Slice::ClassDef::kindOf() const
{
    return "class";
}

void
Slice::ClassDef::visit(ParserVisitor* visitor)
{
    auto self = static_pointer_cast<ClassDef>(shared_from_this());
    if (visitor->visitClassDefStart(self))
    {
        visitContents(visitor);
        visitor->visitClassDefEnd(self);
    }
}

int32_t
Slice::ClassDef::compactId() const
{
    return _compactId;
}

const MetadataList&
Slice::ClassDef::getMetadata() const
{
    return _declaration->getMetadata();
}

void
Slice::ClassDef::setMetadata(MetadataList metadata)
{
    _declaration->setMetadata(std::move(metadata));
}

void
Slice::ClassDef::appendMetadata(MetadataList metadata)
{
    _declaration->appendMetadata(std::move(metadata));
}

const SourceSpan&
Slice::ClassDef::baseSpan() const
{
    return _baseSpan;
}

ContainedPtr
Slice::ClassDef::compactIdConstant() const
{
    return _compactIdConstant;
}

const SourceSpan&
Slice::ClassDef::compactIdConstantSpan() const
{
    return _compactIdConstantSpan;
}

Slice::ClassDef::ClassDef(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    int32_t id,
    ContainedPtr idConstant,
    const SourceSpan& idConstantSpan,
    ClassDefPtr base,
    const SourceSpan& baseSpan)
    : Contained(container, name, span),
      _base(std::move(base)),
      _baseSpan(baseSpan),
      _compactId(id),
      _compactIdConstant(std::move(idConstant)),
      _compactIdConstantSpan(idConstantSpan)
{
    if (_compactId != -1 && !name.empty())
    {
        unit()->addTypeId(_compactId, scoped());
    }
}

// ----------------------------------------------------------------------
// InterfaceDecl
// ----------------------------------------------------------------------

void
Slice::InterfaceDecl::destroy()
{
    _definition = nullptr;
}

InterfaceDefPtr
Slice::InterfaceDecl::definition() const
{
    return _definition;
}

size_t
Slice::InterfaceDecl::minWireSize() const
{
    return 2; // a null proxy is encoded on 2 bytes
}

string
Slice::InterfaceDecl::getOptionalFormat() const
{
    return "FSize"; // with the 1.1 encoding, the size of a proxy is encoded using a fixed-length size
}

bool
Slice::InterfaceDecl::isVariableLength() const
{
    return true;
}

string
Slice::InterfaceDecl::kindOf() const
{
    return "interface";
}

void
Slice::InterfaceDecl::visit(ParserVisitor* visitor)
{
    visitor->visitInterfaceDecl(shared_from_this());
}

void
Slice::InterfaceDecl::checkBasesAreLegal(
    const string& name,
    const SourceSpan& span,
    const InterfaceList& bases,
    const UnitPtr& unit)
{
    // Check whether, for multiple inheritance, any of the bases define the same operations.
    if (bases.size() > 1)
    {
        //
        // We have multiple inheritance. Build a list of paths through the
        // inheritance graph, such that multiple inheritance is legal if
        // the union of the names defined in classes on each path are disjoint.
        //
        GraphPartitionList gpl;
        for (const auto& base : bases)
        {
            InterfaceList cl;
            gpl.push_back(cl);
            addPartition(gpl, gpl.rbegin(), base);
        }

        //
        // We now have a list of partitions, with each partition containing
        // a list of class definitions. Turn the list of partitions of class
        // definitions into a list of sets of strings, with each
        // set containing the names of operations and data members defined in
        // the classes in each partition.
        //
        StringPartitionList spl = toStringPartitionList(gpl);

        //
        // Multiple inheritance is legal if no two partitions contain a common
        // name (that is, if the union of the intersections of all possible pairs
        // of partitions is empty).
        //
        checkPairIntersections(spl, name, span, unit);
    }
}

Slice::InterfaceDecl::InterfaceDecl(const ContainerPtr& container, const string& name, const SourceSpan& span)
    : Contained(container, name, span)
{
}

// Return `true` if the interface definition `idp` is on one of the interface lists in `gpl`, `false` otherwise.
bool
Slice::InterfaceDecl::isInList(const GraphPartitionList& gpl, const InterfaceDefPtr& interfaceDef)
{
    for (const auto& i : gpl)
    {
        if (any_of(
                i.begin(),
                i.end(),
                [scope = interfaceDef->scoped()](const auto& other) { return other->scoped() == scope; }))
        {
            return true;
        }
    }
    return false;
}

void
Slice::InterfaceDecl::addPartition(
    GraphPartitionList& partitions,
    const GraphPartitionList::reverse_iterator& tail,
    const InterfaceDefPtr& base)
{
    // If this base is on one of the partition lists already, do nothing.
    if (isInList(partitions, base))
    {
        return;
    }

    // Put the current base at the end of the current partition.
    tail->push_back(base);

    // If the base has bases in turn, recurse, adding the first base of base (the left-most "grandbase") to the current
    // partition.
    if (base->bases().size())
    {
        addPartition(partitions, tail, *(base->bases().begin()));
    }

    // If the base has multiple bases, each of the "grandbases" except for the left-most (which we just dealt with)
    // adds a new partition.
    if (base->bases().size() > 1)
    {
        InterfaceList grandBases = base->bases();
        auto i = grandBases.begin();
        while (++i != grandBases.end())
        {
            InterfaceList cl;
            partitions.push_back(cl);
            addPartition(partitions, partitions.rbegin(), *i);
        }
    }
}

//
// Convert the list of partitions of interface definitions into a
// list of lists, with each member list containing the operation
// names defined by the interfaces in each partition.
//
InterfaceDecl::StringPartitionList
Slice::InterfaceDecl::toStringPartitionList(const GraphPartitionList& partitions)
{
    StringPartitionList spl;
    for (const auto& interfaces : partitions)
    {
        StringList sl;
        for (const auto& interfaceDefinition : interfaces)
        {
            for (const auto& operation : interfaceDefinition->operations())
            {
                sl.push_back(operation->name());
            }
        }
        spl.push_back(std::move(sl));
    }
    return spl;
}

//
// For all (unique) pairs of string lists, check whether an identifier in one list occurs
// in the other and, if so, complain.
//
void
Slice::InterfaceDecl::checkPairIntersections(
    const StringPartitionList& stringPartitions,
    const string& name,
    const SourceSpan& span,
    const UnitPtr& unit)
{
    set<string> reported;
    for (auto i = stringPartitions.begin(); i != stringPartitions.end(); ++i)
    {
        auto cursor = i;
        ++cursor;
        for (auto j = cursor; j != stringPartitions.end(); ++j)
        {
            for (const auto& s1 : *i)
            {
                for (const auto& s2 : *j)
                {
                    if (s1 == s2 && reported.find(s1) == reported.end())
                    {
                        ostringstream os;
                        os << "ambiguous multiple inheritance: '" << name << "' inherits operation '" << s1
                           << "' from two or more unrelated base interfaces";
                        unit->error(span, os.str());
                        reported.insert(s1);
                    }
                    else if (
                        !CICompare()(s1, s2) && !CICompare()(s2, s1) && reported.find(s1) == reported.end() &&
                        reported.find(s2) == reported.end())
                    {
                        ostringstream os;
                        os << "ambiguous multiple inheritance: '" << name << "' inherits operations '" << s1
                           << "' and '" << s2
                           << "', which differ only in capitalization, from unrelated base interfaces";
                        unit->error(span, os.str());
                        reported.insert(s1);
                        reported.insert(s2);
                    }
                }
            }
        }
    }
}

// ----------------------------------------------------------------------
// InterfaceDef
// ----------------------------------------------------------------------

void
Slice::InterfaceDef::destroy()
{
    _declaration = nullptr;
    _bases.clear();
    destroyContents();
}

OperationPtr
Slice::InterfaceDef::createOperation(
    const string& name,
    const SourceSpan& span,
    const TypePtr& returnType,
    const SourceSpan& returnTypeSpan,
    bool isOptional,
    int32_t tag,
    ContainedPtr tagConstant,
    const SourceSpan& tagConstantSpan,
    Operation::Mode mode)
{
    OperationPtr op = make_shared<Operation>(
        shared_from_this(),
        name,
        span,
        returnType,
        returnTypeSpan,
        isOptional,
        tag,
        std::move(tagConstant),
        tagConstantSpan,
        mode);

    if (!name.empty())
    {
        bool hasConflictingIdentifier = doesNameConflict(name, span, "operation", _contents);
        reportIllegalSuffixOrUnderscore(name, span);

        // Check whether any base has an operation with the same name already
        for (const auto& baseInterface : _bases)
        {
            vector<string> baseNames;
            for (const auto& baseOp : baseInterface->allOperations())
            {
                baseNames.push_back(baseOp->name());
            }
            if (!checkBaseOperationNames(name, span, baseNames))
            {
                hasConflictingIdentifier = true;
                break;
            }
        }

        // Check the operations of the Object pseudo-interface unless we're generating code for Object itself.
        if (scoped() != "::Ice::Object" &&
            !checkBaseOperationNames(name, span, {"ice_id", "ice_ids", "ice_ping", "ice_isA"}))
        {
            hasConflictingIdentifier = true;
        }

        if (!hasConflictingIdentifier)
        {
            // If this operation's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(op);
        }
    }

    _contents.push_back(op);
    return op;
}

bool
Slice::InterfaceDef::checkBaseOperationNames(
    const string& name,
    const SourceSpan& span,
    const vector<string>& baseNames)
{
    string nameInLowercase = IceInternal::toLower(name);

    for (const auto& baseName : baseNames)
    {
        if (baseName == name)
        {
            ostringstream os;
            os << "operation '" << name << "' is already defined as an operation in a base interface";
            unit()->error(span, os.str());
            return false;
        }

        string baseNameInLowercase = IceInternal::toLower(baseName);

        if (baseNameInLowercase == nameInLowercase)
        {
            ostringstream os;
            os << "operation '" << name << "' differs only in capitalization from operation"
               << " '" << baseName << "', which is defined in a base interface";
            unit()->error(span, os.str());
            return false;
        }
    }
    return true;
}

InterfaceDeclPtr
Slice::InterfaceDef::declaration() const
{
    return _declaration;
}

InterfaceList
Slice::InterfaceDef::bases() const
{
    return _bases;
}

InterfaceList
Slice::InterfaceDef::allBases() const
{
    InterfaceList result = _bases;
    result.sort(containedCompare);
    for (const auto& p : _bases)
    {
        result.merge(p->allBases(), containedCompare);
        result.unique(containedEqual);
    }
    return result;
}

OperationList
Slice::InterfaceDef::operations() const
{
    OperationList result;
    for (const auto& p : _contents)
    {
        OperationPtr q = dynamic_pointer_cast<Operation>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

OperationList
Slice::InterfaceDef::allOperations() const
{
    OperationList result = allInheritedOperations();

    for (const auto& q : operations())
    {
        if (none_of(
                result.begin(),
                result.end(),
                [name = q->name()](const auto& other) { return other->name() == name; }))
        {
            result.push_back(q);
        }
    }
    return result;
}

OperationList
Slice::InterfaceDef::allInheritedOperations() const
{
    OperationList result;
    for (const auto& p : _bases)
    {
        for (const auto& q : p->allOperations())
        {
            if (none_of(
                    result.begin(),
                    result.end(),
                    [name = q->name()](const auto& other) { return other->name() == name; }))
            {
                result.push_back(q);
            }
        }
    }
    return result;
}

string
Slice::InterfaceDef::kindOf() const
{
    return "interface";
}

void
Slice::InterfaceDef::visit(ParserVisitor* visitor)
{
    auto self = static_pointer_cast<InterfaceDef>(shared_from_this());
    if (visitor->visitInterfaceDefStart(self))
    {
        visitContents(visitor);
        visitor->visitInterfaceDefEnd(self);
    }
}

StringList
Slice::InterfaceDef::ids() const
{
    StringList ids;
    InterfaceList bases = allBases();
    std::transform(bases.begin(), bases.end(), back_inserter(ids), [](const auto& c) { return c->scoped(); });
    ids.push_back(scoped());
    ids.emplace_back("::Ice::Object");
    ids.sort();
    ids.unique();
    return ids;
}

const MetadataList&
Slice::InterfaceDef::getMetadata() const
{
    return _declaration->getMetadata();
}

void
Slice::InterfaceDef::setMetadata(MetadataList metadata)
{
    _declaration->setMetadata(std::move(metadata));
}

void
Slice::InterfaceDef::appendMetadata(MetadataList metadata)
{
    _declaration->appendMetadata(std::move(metadata));
}

const vector<SourceSpan>&
Slice::InterfaceDef::baseSpans() const
{
    return _baseSpans;
}

Slice::InterfaceDef::InterfaceDef(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    InterfaceList bases,
    vector<SourceSpan> baseSpans)
    : Contained(container, name, span),
      _bases(std::move(bases)),
      _baseSpans(std::move(baseSpans))
{
}

// ----------------------------------------------------------------------
// Operation
// ----------------------------------------------------------------------

InterfaceDefPtr
Slice::Operation::parentInterface() const
{
    return dynamic_pointer_cast<InterfaceDef>(_container);
}

TypePtr
Slice::Operation::returnType() const
{
    return _returnType;
}

bool
Slice::Operation::returnIsOptional() const
{
    return _returnIsOptional;
}

int32_t
Slice::Operation::returnTag() const
{
    return _returnTag;
}

Operation::Mode
Slice::Operation::mode() const
{
    return _mode;
}

bool
Slice::Operation::hasMarshaledResult() const
{
    InterfaceDefPtr intf = parentInterface();
    assert(intf);
    if (intf->hasMetadata("marshaled-result") || hasMetadata("marshaled-result"))
    {
        if (returnType() && isMutableAfterReturnType(returnType()))
        {
            return true;
        }

        for (const auto& p : outParameters())
        {
            if (isMutableAfterReturnType(p->type()))
            {
                return true;
            }
        }
    }
    return false;
}

ParameterPtr
Slice::Operation::createParameter(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    const SourceSpan& typeSpan,
    bool isOptional,
    int32_t tag,
    ContainedPtr tagConstant,
    const SourceSpan& tagConstantSpan)
{
    ParameterPtr p = make_shared<Parameter>(
        shared_from_this(),
        name,
        span,
        type,
        typeSpan,
        isOptional,
        tag,
        std::move(tagConstant),
        tagConstantSpan);

    if (!name.empty())
    {
        if (!doesNameConflict(name, span, "parameter", _contents))
        {
            // If this parameter's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(p);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    if (isOptional)
    {
        // Check for a duplicate tag.
        const string msg = "tag for optional parameter '" + name + "' is already in use";
        if (_returnIsOptional && tag == _returnTag)
        {
            unit()->error(span, msg);
        }
        else
        {
            for (const auto& param : parameters())
            {
                if (param->isOptional() && param->tag() == tag)
                {
                    unit()->error(span, msg);
                    break;
                }
            }
        }
    }

    _contents.push_back(p);
    return p;
}

ParameterList
Slice::Operation::parameters() const
{
    ParameterList result;
    for (const auto& p : _contents)
    {
        ParameterPtr q = dynamic_pointer_cast<Parameter>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

ParameterList
Slice::Operation::inParameters() const
{
    ParameterList result;
    for (const auto& p : parameters())
    {
        if (!p->isOutParam())
        {
            result.push_back(p);
        }
    }
    return result;
}

ParameterList
Slice::Operation::sortedInParameters() const
{
    // First sort each parameter into either 'required' or 'optional'.
    ParameterList required, optional;
    for (const auto& param : inParameters())
    {
        if (param->isOptional())
        {
            optional.push_back(param);
        }
        else
        {
            required.push_back(param);
        }
    }

    // Then, sort the optional parameters by their tags.
    optional.sort(compareTag<ParameterPtr>);

    // Finally, append the 'optional' list to the end of 'required' and return it.
    required.splice(required.end(), optional);
    return required;
}

ParameterList
Slice::Operation::outParameters() const
{
    ParameterList result;
    for (const auto& p : parameters())
    {
        if (p->isOutParam())
        {
            result.push_back(p);
        }
    }
    return result;
}

ParameterPtr
Slice::Operation::returnParameter(const string& name)
{
    if (_returnType)
    {
        ParameterPtr returnParam = make_shared<Parameter>(
            shared_from_this(),
            name,
            _span,
            _returnType,
            _returnTypeSpan,
            _returnIsOptional,
            _returnTag,
            _returnTagConstant,
            _returnTagConstantSpan);

        // Remove xxx:identifier metadata: we don't want to rename the return parameter to be the remapped operation
        // name.
        MetadataList metadata = getMetadata();
        const string xxxIdentifier = unit()->languageName() + ":identifier";
        metadata.erase(
            remove_if(
                metadata.begin(),
                metadata.end(),
                [&xxxIdentifier](const MetadataPtr& m) { return m->directive() == xxxIdentifier; }),
            metadata.end());

        returnParam->setMetadata(metadata);
        return returnParam;
    }
    else
    {
        return nullptr;
    }
}

ParameterList
Slice::Operation::sortedReturnAndOutParameters(const string& returnName)
{
    // We get the return and out parameters, and filter out any optional parameters into a separate 'optional' list.
    ParameterList required = outParameters();
    if (_returnType)
    {
        required.push_back(returnParameter(returnName));
    }

    ParameterList optional;

    // First sort each parameter into either 'required' or 'optional'.
    for (auto i = required.begin(); i != required.end();)
    {
        if ((*i)->isOptional())
        {
            optional.push_back(*i);
            i = required.erase(i);
        }
        else
        {
            ++i;
        }
    }

    // Then, sort the optional parameters by their tags.
    optional.sort(compareTag<ParameterPtr>);

    // Finally, append the 'optional' list to the end of 'required' and return it.
    required.splice(required.end(), optional);
    return required;
}

ExceptionList
Slice::Operation::throws() const
{
    return _throws;
}

const vector<SourceSpan>&
Slice::Operation::throwsSpans() const
{
    return _throwsSpans;
}

void
Slice::Operation::setExceptionList(
    const ExceptionList& exceptions,
    vector<SourceSpan> exceptionSpans,
    const SourceSpan& span)
{
    _throws = exceptions;
    _throwsSpans = std::move(exceptionSpans);

    // Check that no exception occurs more than once in the throws clause.
    ExceptionList uniqueExceptions = exceptions;
    uniqueExceptions.sort(containedCompare);
    uniqueExceptions.unique(containedEqual);
    if (uniqueExceptions.size() != exceptions.size())
    {
        // At least one exception appears twice.
        ExceptionList tmp = exceptions;
        tmp.sort(containedCompare);
        ExceptionList duplicates;
        set_difference(
            tmp.begin(),
            tmp.end(),
            uniqueExceptions.begin(),
            uniqueExceptions.end(),
            back_inserter(duplicates),
            containedCompare);
        ostringstream os;
        os << "operation '" << name() << "' has a throws clause with ";
        if (duplicates.size() == 1)
        {
            os << "a ";
        }
        os << "duplicate exception";
        if (duplicates.size() > 1)
        {
            os << "s";
        }
        auto i = duplicates.begin();
        os << ": '" << (*i)->name() << "'";
        for (i = ++i; i != duplicates.end(); ++i)
        {
            os << ", '" << (*i)->name() << "'";
        }
        unit()->error(span, os.str());
    }
}

bool
Slice::Operation::sendsClasses() const
{
    for (const auto& i : inParameters())
    {
        if (i->type()->usesClasses())
        {
            return true;
        }
    }
    return false;
}

bool
Slice::Operation::returnsClasses() const
{
    TypePtr t = returnType();
    if (t && t->usesClasses())
    {
        return true;
    }

    for (const auto& i : outParameters())
    {
        if (i->type()->usesClasses())
        {
            return true;
        }
    }
    return false;
}

bool
Slice::Operation::returnsData() const
{
    return returnsAnyValues() || !throws().empty();
}

bool
Slice::Operation::returnsAnyValues() const
{
    return returnType() || !outParameters().empty();
}

bool
Slice::Operation::returnsMultipleValues() const
{
    size_t count = outParameters().size();

    if (returnType())
    {
        ++count;
    }

    return count > 1;
}

bool
Slice::Operation::sendsOptionals() const
{
    for (const auto& i : inParameters())
    {
        if (i->isOptional())
        {
            return true;
        }
    }
    return false;
}

bool
Slice::Operation::receivesOptionals() const
{
    for (const auto& i : outParameters())
    {
        if (i->isOptional())
        {
            return true;
        }
    }
    return returnIsOptional();
}

optional<FormatType>
Slice::Operation::format() const
{
    optional<FormatType> format = parseFormatMetadata();
    if (!format)
    {
        ContainedPtr cont = dynamic_pointer_cast<Contained>(container());
        assert(cont);
        format = cont->parseFormatMetadata();
    }
    return format;
}

string
Slice::Operation::kindOf() const
{
    return "operation";
}

void
Slice::Operation::visit(ParserVisitor* visitor)
{
    visitor->visitOperation(static_pointer_cast<Operation>(shared_from_this()));
}

void
Slice::Operation::destroy()
{
    destroyContents();
}

const SourceSpan&
Slice::Operation::returnTypeSpan() const
{
    return _returnTypeSpan;
}

ContainedPtr
Slice::Operation::returnTagConstant() const
{
    return _returnTagConstant;
}

const SourceSpan&
Slice::Operation::returnTagConstantSpan() const
{
    return _returnTagConstantSpan;
}

Slice::Operation::Operation(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    TypePtr returnType,
    const SourceSpan& returnTypeSpan,
    bool returnIsOptional,
    int32_t returnTag,
    ContainedPtr returnTagConstant,
    const SourceSpan& returnTagConstantSpan,
    Mode mode)
    : Contained(container, name, span),
      _returnType(std::move(returnType)),
      _returnTypeSpan(returnTypeSpan),
      _returnIsOptional(returnIsOptional),
      _returnTag(returnTag),
      _returnTagConstant(std::move(returnTagConstant)),
      _returnTagConstantSpan(returnTagConstantSpan),
      _mode(mode)
{
}

// ----------------------------------------------------------------------
// Exception
// ----------------------------------------------------------------------

void
Slice::Exception::destroy()
{
    _base = nullptr;
    destroyContents();
}

DataMemberPtr
Slice::Exception::createDataMember(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    const SourceSpan& typeSpan,
    bool isOptional,
    int32_t tag,
    ContainedPtr tagConstant,
    const SourceSpan& tagConstantSpan,
    SyntaxTreeBasePtr defaultValueType,
    optional<string> defaultValueString,
    const SourceSpan& defaultValueSpan)
{
    if (defaultValueString)
    {
        // Validate the default value.
        if (!validateConstant(name, span, type, defaultValueType, *defaultValueString, defaultValueSpan, false))
        {
            // Create the data member anyway, just without the default value.
            defaultValueType = nullptr;
            defaultValueString = nullopt;
        }
    }

    DataMemberPtr member = make_shared<DataMember>(
        shared_from_this(),
        name,
        span,
        type,
        typeSpan,
        isOptional,
        tag,
        std::move(tagConstant),
        tagConstantSpan,
        std::move(defaultValueType),
        std::move(defaultValueString),
        defaultValueSpan);

    if (!name.empty())
    {
        if (!doesNameConflict(name, span, "data member", _contents))
        {
            // If this data member's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(member);
        }

        reportIllegalSuffixOrUnderscore(name, span);

        // Check whether any bases have defined a member with the same name already.
        for (const auto& q : allBases())
        {
            for (const auto& baseMember : q->dataMembers())
            {
                if (baseMember->name() == name)
                {
                    ostringstream os;
                    os << "data member '" << name << "' is already defined as a data member in a base exception";
                    unit()->error(span, os.str());
                    break;
                }

                string baseName = IceInternal::toLower(baseMember->name());
                string newName = IceInternal::toLower(name);
                if (baseName == newName) // TODO use ciCompare
                {
                    ostringstream os;
                    os << "data member '" << name << "' differs only in capitalization from data member '"
                       << baseMember->name() << "', which is defined in a base exception";
                    unit()->error(span, os.str());
                }
            }
        }
    }

    if (isOptional)
    {
        // Validate the tag.
        for (const auto& q : dataMembers())
        {
            if (q->isOptional() && tag == q->tag())
            {
                unit()->error(span, "tag for optional data member '" + name + "' is already in use");
                break;
            }
        }
    }

    _contents.push_back(member);
    return member;
}

DataMemberList
Slice::Exception::dataMembers() const
{
    DataMemberList result;
    for (const auto& p : _contents)
    {
        DataMemberPtr q = dynamic_pointer_cast<DataMember>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

DataMemberList
Slice::Exception::orderedOptionalDataMembers() const
{
    return filterOrderedOptionalDataMembers(dataMembers());
}

// Return the data members of this exception and its parent exceptions, in base-to-derived order.
DataMemberList
Slice::Exception::allDataMembers() const
{
    DataMemberList result;

    // Check if we have a base exception. If so, recursively get the data members of the base exception(s).
    if (base())
    {
        result = base()->allDataMembers();
    }

    // Append this exceptions's data members.
    DataMemberList myMembers = dataMembers();
    result.splice(result.end(), myMembers);
    return result;
}

DataMemberList
Slice::Exception::classDataMembers() const
{
    DataMemberList result;
    for (const auto& p : _contents)
    {
        DataMemberPtr q = dynamic_pointer_cast<DataMember>(p);
        if (q && q->type()->isClassType())
        {
            result.push_back(q);
        }
    }
    return result;
}

ExceptionPtr
Slice::Exception::base() const
{
    return _base;
}

ExceptionList
Slice::Exception::allBases() const
{
    ExceptionList result;
    if (_base)
    {
        result = _base->allBases();
        result.push_front(_base);
    }
    return result;
}

bool
Slice::Exception::isBaseOf(const ExceptionPtr& otherException) const
{
    string scope = scoped();
    if (scope == otherException->scoped())
    {
        return false;
    }

    for (const auto& i : otherException->allBases())
    {
        if (i->scoped() == scope)
        {
            return true;
        }
    }
    return false;
}

bool
Slice::Exception::usesClasses() const
{
    for (const auto& i : dataMembers())
    {
        if (i->type()->usesClasses())
        {
            return true;
        }
    }

    if (_base)
    {
        return _base->usesClasses();
    }
    return false;
}

string
Slice::Exception::kindOf() const
{
    return "exception";
}

void
Slice::Exception::visit(ParserVisitor* visitor)
{
    auto self = static_pointer_cast<Exception>(shared_from_this());
    if (visitor->visitExceptionStart(self))
    {
        visitContents(visitor);
        visitor->visitExceptionEnd(self);
    }
}

const SourceSpan&
Slice::Exception::baseSpan() const
{
    return _baseSpan;
}

Slice::Exception::Exception(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    ExceptionPtr base,
    const SourceSpan& baseSpan)
    : Contained(container, name, span),
      _base(std::move(base)),
      _baseSpan(baseSpan)
{
}

// ----------------------------------------------------------------------
// Struct
// ----------------------------------------------------------------------

DataMemberPtr
Slice::Struct::createDataMember(
    const string& name,
    const SourceSpan& span,
    const TypePtr& type,
    const SourceSpan& typeSpan,
    SyntaxTreeBasePtr defaultValueType,
    optional<string> defaultValueString,
    const SourceSpan& defaultValueSpan)
{
    // Structures cannot contain themselves.
    if (type && type.get() == this)
    {
        unit()->error(span, "struct '" + this->name() + "' cannot contain itself");
        return nullptr;
    }

    if (defaultValueString)
    {
        // Validate the default value.
        if (!validateConstant(name, span, type, defaultValueType, *defaultValueString, defaultValueSpan, false))
        {
            // Create the data member anyway, just without the default value.
            defaultValueType = nullptr;
            defaultValueString = nullopt;
        }
    }

    DataMemberPtr member = make_shared<DataMember>(
        shared_from_this(),
        name,
        span,
        type,
        typeSpan,
        false,
        -1,
        nullptr,
        SourceSpan{},
        std::move(defaultValueType),
        std::move(defaultValueString),
        defaultValueSpan);

    if (!name.empty())
    {
        if (!doesNameConflict(name, span, "data member", _contents))
        {
            // If this data member's identifier doesn't conflict with another definition,
            // add it to the unit's contentMap so it can be looked up later.
            unit()->addContent(member);
        }

        reportIllegalSuffixOrUnderscore(name, span);
    }

    _contents.push_back(member);
    return member;
}

DataMemberList
Slice::Struct::dataMembers() const
{
    DataMemberList result;
    for (const auto& p : _contents)
    {
        DataMemberPtr q = dynamic_pointer_cast<DataMember>(p);
        if (q)
        {
            result.push_back(q);
        }
    }
    return result;
}

DataMemberList
Slice::Struct::classDataMembers() const
{
    DataMemberList result;
    for (const auto& p : dataMembers())
    {
        if (p->type()->isClassType())
        {
            result.push_back(p);
        }
    }
    return result;
}

string
Slice::Struct::getOptionalFormat() const
{
    return isVariableLength() ? "FSize" : "VSize";
}

bool
Slice::Struct::usesClasses() const
{
    for (const auto& i : dataMembers())
    {
        if (i->type() && i->type()->usesClasses())
        {
            return true;
        }
    }
    return false;
}

size_t
Slice::Struct::minWireSize() const
{
    // At least the sum of the minimum member sizes.
    size_t sz = 0;
    for (const auto& i : dataMembers())
    {
        sz += i->type()->minWireSize();
    }
    return sz;
}

bool
Slice::Struct::isVariableLength() const
{
    for (const auto& i : dataMembers())
    {
        if (i->type()->isVariableLength())
        {
            return true;
        }
    }
    return false;
}

string
Slice::Struct::kindOf() const
{
    return "struct";
}

void
Slice::Struct::visit(ParserVisitor* visitor)
{
    auto self = static_pointer_cast<Struct>(shared_from_this());
    if (visitor->visitStructStart(self))
    {
        visitContents(visitor);
        visitor->visitStructEnd(self);
    }
}

void
Slice::Struct::destroy()
{
    destroyContents();
}

Slice::Struct::Struct(const ContainerPtr& container, const string& name, const SourceSpan& span)
    : Contained(container, name, span)
{
}

// ----------------------------------------------------------------------
// Sequence
// ----------------------------------------------------------------------

TypePtr
Slice::Sequence::type() const
{
    return _type;
}

MetadataList
Slice::Sequence::typeMetadata() const
{
    return _typeMetadata;
}

void
Slice::Sequence::setTypeMetadata(MetadataList metadata)
{
    _typeMetadata = std::move(metadata);
}

bool
Slice::Sequence::usesClasses() const
{
    return _type && _type->usesClasses();
}

size_t
Slice::Sequence::minWireSize() const
{
    return 1; // An empty sequence.
}

bool
Slice::Sequence::isVariableLength() const
{
    return true;
}

string
Slice::Sequence::getOptionalFormat() const
{
    return _type->isVariableLength() ? "FSize" : "VSize";
}

string
Slice::Sequence::kindOf() const
{
    return "sequence";
}

void
Slice::Sequence::visit(ParserVisitor* visitor)
{
    visitor->visitSequence(shared_from_this());
}

const SourceSpan&
Slice::Sequence::typeSpan() const
{
    return _typeSpan;
}

Slice::Sequence::Sequence(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    TypePtr type,
    const SourceSpan& typeSpan,
    MetadataList typeMetadata)
    : Contained(container, name, span),
      _type(std::move(type)),
      _typeSpan(typeSpan),
      _typeMetadata(std::move(typeMetadata))
{
}

// ----------------------------------------------------------------------
// Dictionary
// ----------------------------------------------------------------------

TypePtr
Slice::Dictionary::keyType() const
{
    return _keyType;
}

TypePtr
Slice::Dictionary::valueType() const
{
    return _valueType;
}

MetadataList
Slice::Dictionary::keyMetadata() const
{
    return _keyMetadata;
}

MetadataList
Slice::Dictionary::valueMetadata() const
{
    return _valueMetadata;
}

void
Slice::Dictionary::setKeyMetadata(MetadataList metadata)
{
    _keyMetadata = std::move(metadata);
}

void
Slice::Dictionary::setValueMetadata(MetadataList metadata)
{
    _valueMetadata = std::move(metadata);
}

bool
Slice::Dictionary::usesClasses() const
{
    return _valueType && _valueType->usesClasses();
}

size_t
Slice::Dictionary::minWireSize() const
{
    return 1; // An empty dictionary.
}

string
Slice::Dictionary::getOptionalFormat() const
{
    return _keyType->isVariableLength() || _valueType->isVariableLength() ? "FSize" : "VSize";
}

bool
Slice::Dictionary::isVariableLength() const
{
    return true;
}

string
Slice::Dictionary::kindOf() const
{
    return "dictionary";
}

void
Slice::Dictionary::visit(ParserVisitor* visitor)
{
    visitor->visitDictionary(shared_from_this());
}

// Checks whether the provided type is a legal dictionary key type.
// Legal key types are integral types, string, and structs that only contain other legal key types.
bool
Slice::Dictionary::isLegalKeyType(const TypePtr& type)
{
    BuiltinPtr bp = dynamic_pointer_cast<Builtin>(type);
    if (bp)
    {
        switch (bp->kind())
        {
            case Builtin::KindByte:
            case Builtin::KindBool:
            case Builtin::KindShort:
            case Builtin::KindInt:
            case Builtin::KindLong:
            case Builtin::KindString:
            {
                return true;
            }

            case Builtin::KindFloat:
            case Builtin::KindDouble:
            case Builtin::KindObjectProxy:
            case Builtin::KindValue:
            {
                return false;
            }
        }
    }

    if (dynamic_pointer_cast<Enum>(type))
    {
        return true;
    }

    StructPtr structPtr = dynamic_pointer_cast<Struct>(type);
    if (structPtr)
    {
        for (const auto& dm : structPtr->dataMembers())
        {
            if (dm->type() && !isLegalKeyType(dm->type()))
            {
                return false;
            }
        }
        return true;
    }

    return false;
}

const SourceSpan&
Slice::Dictionary::keyTypeSpan() const
{
    return _keyTypeSpan;
}

const SourceSpan&
Slice::Dictionary::valueTypeSpan() const
{
    return _valueTypeSpan;
}

Slice::Dictionary::Dictionary(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    TypePtr keyType,
    const SourceSpan& keyTypeSpan,
    MetadataList keyMetadata,
    TypePtr valueType,
    const SourceSpan& valueTypeSpan,
    MetadataList valueMetadata)
    : Contained(container, name, span),
      _keyType(std::move(keyType)),
      _keyTypeSpan(keyTypeSpan),
      _valueType(std::move(valueType)),
      _valueTypeSpan(valueTypeSpan),
      _keyMetadata(std::move(keyMetadata)),
      _valueMetadata(std::move(valueMetadata))
{
}

// ----------------------------------------------------------------------
// Enum
// ----------------------------------------------------------------------

EnumeratorPtr
Slice::Enum::createEnumerator(
    const string& name,
    const SourceSpan& span,
    optional<int32_t> explicitValue,
    ContainedPtr valueConstant,
    const SourceSpan& valueConstantSpan)
{
    // Validate the enumerator's name.
    doesNameConflict(name, span, "enumerator", _contents); // Ignore return value.
    reportIllegalSuffixOrUnderscore(name, span);           // Ignore return value.

    // Determine the enumerator's value, and check that it's valid.
    int32_t nextValue;
    if (explicitValue)
    {
        // If an explicit value was provided, the parser already checks that it's between `0` and `int32_t::max`.
        _hasExplicitValues = true;
        nextValue = *explicitValue;
    }
    else
    {
        if (_lastValue == numeric_limits<int32_t>::max())
        {
            ostringstream os;
            os << "value for enumerator '" << name << "' is out of range";
            unit()->error(span, os.str());
            nextValue = numeric_limits<int32_t>::min(); // Wrap around to the minimum value.
        }
        else
        {
            // If the enumerator was not assigned an explicit value,
            // we automatically assign it one more than the previous enumerator.
            nextValue = _lastValue + 1;
        }
    }

    bool checkForDuplicates = true;
    // Negative values indicate this is a bogus enumerator that is only created for error-recovery purposes.
    if (nextValue >= 0)
    {
        if (nextValue > _maxValue)
        {
            _maxValue = nextValue;
            checkForDuplicates = false;
        }
        if (nextValue < _minValue)
        {
            _minValue = nextValue;
            checkForDuplicates = false;
        }
    }

    // Check if the enumerator's value is already in use.
    if (checkForDuplicates)
    {
        for (const auto& r : enumerators())
        {
            if (r->value() == nextValue)
            {
                ostringstream os;
                os << "enumerator '" << name << "' has the same value as enumerator '" << r->name() << "'";
                unit()->error(span, os.str());
            }
        }
    }

    // Create the enumerator.
    ContainerPtr cont = shared_from_this();
    EnumeratorPtr p = make_shared<Enumerator>(cont, name, span, nextValue, std::move(valueConstant), valueConstantSpan);
    unit()->addContent(p);
    _contents.push_back(p);
    _lastValue = nextValue;
    return p;
}

bool
Slice::Enum::hasExplicitValues() const
{
    return _hasExplicitValues;
}

int32_t
Slice::Enum::minValue() const
{
    return static_cast<int>(_minValue);
}

int32_t
Slice::Enum::maxValue() const
{
    return static_cast<int>(_maxValue);
}

size_t
Slice::Enum::minWireSize() const
{
    return 1;
}

string
Slice::Enum::getOptionalFormat() const
{
    return "Size";
}

bool
Slice::Enum::isVariableLength() const
{
    return true;
}

string
Slice::Enum::kindOf() const
{
    return "enumeration";
}

void
Slice::Enum::visit(ParserVisitor* visitor)
{
    visitor->visitEnum(static_pointer_cast<Enum>(shared_from_this()));
}

void
Slice::Enum::destroy()
{
    destroyContents();
}

Slice::Enum::Enum(const ContainerPtr& container, const string& name, const SourceSpan& span)
    : Contained(container, name, span)
{
}

// ----------------------------------------------------------------------
// Enumerator
// ----------------------------------------------------------------------

string
Slice::Enumerator::kindOf() const
{
    return "enumerator";
}

int32_t
Slice::Enumerator::value() const
{
    return _value;
}

void
Slice::Enumerator::visit(ParserVisitor*)
{
    // TODO we should probably visit enumerators, even if only for validation purposes.
}

ContainedPtr
Slice::Enumerator::valueConstant() const
{
    return _valueConstant;
}

const SourceSpan&
Slice::Enumerator::valueConstantSpan() const
{
    return _valueConstantSpan;
}

Slice::Enumerator::Enumerator(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    int32_t value,
    ContainedPtr valueConstant,
    const SourceSpan& valueConstantSpan)
    : Contained(container, name, span),
      _value(value),
      _valueConstant(std::move(valueConstant)),
      _valueConstantSpan(valueConstantSpan)
{
}

// ----------------------------------------------------------------------
// Const
// ----------------------------------------------------------------------

TypePtr
Slice::Const::type() const
{
    return _type;
}

MetadataList
Slice::Const::typeMetadata() const
{
    return _typeMetadata;
}

void
Slice::Const::setTypeMetadata(MetadataList metadata)
{
    _typeMetadata = std::move(metadata);
}

SyntaxTreeBasePtr
Slice::Const::valueType() const
{
    return _valueType;
}

string
Slice::Const::value() const
{
    return _value;
}

string
Slice::Const::kindOf() const
{
    return "constant";
}

void
Slice::Const::visit(ParserVisitor* visitor)
{
    visitor->visitConst(shared_from_this());
}

const SourceSpan&
Slice::Const::typeSpan() const
{
    return _typeSpan;
}

const SourceSpan&
Slice::Const::valueSpan() const
{
    return _valueSpan;
}

Slice::Const::Const(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    TypePtr type,
    const SourceSpan& typeSpan,
    MetadataList typeMetadata,
    SyntaxTreeBasePtr valueType,
    string valueString,
    const SourceSpan& valueSpan)
    : Contained(container, name, span),
      _type(std::move(type)),
      _typeSpan(typeSpan),
      _typeMetadata(std::move(typeMetadata)),
      _valueType(std::move(valueType)),
      _value(std::move(valueString)),
      _valueSpan(valueSpan)
{
}

// ----------------------------------------------------------------------
// Parameter
// ----------------------------------------------------------------------

TypePtr
Slice::Parameter::type() const
{
    return _type;
}

bool
Slice::Parameter::isOutParam() const
{
    return _isOutParam;
}

void
Slice::Parameter::setIsOutParam()
{
    // Emit an error if this parameter was already marked as 'out' (meaning 'out' was written multiple times in a row).
    if (_isOutParam)
    {
        unit()->error(_span, "parameter '" + _name + "' was marked 'out' multiple times");
    }
    _isOutParam = true;
}

bool
Slice::Parameter::isOptional() const
{
    return _optional;
}

int32_t
Slice::Parameter::tag() const
{
    return _tag;
}

string
Slice::Parameter::kindOf() const
{
    return "parameter";
}

void
Slice::Parameter::visit(ParserVisitor* visitor)
{
    visitor->visitParameter(shared_from_this());
}

const SourceSpan&
Slice::Parameter::typeSpan() const
{
    return _typeSpan;
}

ContainedPtr
Slice::Parameter::tagConstant() const
{
    return _tagConstant;
}

const SourceSpan&
Slice::Parameter::tagConstantSpan() const
{
    return _tagConstantSpan;
}

Slice::Parameter::Parameter(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    TypePtr type,
    const SourceSpan& typeSpan,
    bool isOptional,
    int32_t tag,
    ContainedPtr tagConstant,
    const SourceSpan& tagConstantSpan)
    : Contained(container, name, span),
      _type(std::move(type)),
      _typeSpan(typeSpan),
      _optional(isOptional),
      _tag(tag),
      _tagConstant(std::move(tagConstant)),
      _tagConstantSpan(tagConstantSpan)
{
}

// ----------------------------------------------------------------------
// DataMember
// ----------------------------------------------------------------------

TypePtr
Slice::DataMember::type() const
{
    return _type;
}

bool
Slice::DataMember::isOptional() const
{
    return _optional;
}

int32_t
Slice::DataMember::tag() const
{
    return _tag;
}

optional<string>
Slice::DataMember::defaultValue() const
{
    return _defaultValue;
}

SyntaxTreeBasePtr
Slice::DataMember::defaultValueType() const
{
    return _defaultValueType;
}

string
Slice::DataMember::kindOf() const
{
    return "data member";
}

void
Slice::DataMember::visit(ParserVisitor* visitor)
{
    visitor->visitDataMember(shared_from_this());
}

const SourceSpan&
Slice::DataMember::typeSpan() const
{
    return _typeSpan;
}

ContainedPtr
Slice::DataMember::tagConstant() const
{
    return _tagConstant;
}

const SourceSpan&
Slice::DataMember::tagConstantSpan() const
{
    return _tagConstantSpan;
}

const SourceSpan&
Slice::DataMember::defaultValueSpan() const
{
    return _defaultValueSpan;
}

Slice::DataMember::DataMember(
    const ContainerPtr& container,
    const string& name,
    const SourceSpan& span,
    TypePtr type,
    const SourceSpan& typeSpan,
    bool isOptional,
    int32_t tag,
    ContainedPtr tagConstant,
    const SourceSpan& tagConstantSpan,
    SyntaxTreeBasePtr defaultValueType,
    optional<string> defaultValueString,
    const SourceSpan& defaultValueSpan)
    : Contained(container, name, span),
      _type(std::move(type)),
      _typeSpan(typeSpan),
      _optional(isOptional),
      _tag(tag),
      _tagConstant(std::move(tagConstant)),
      _tagConstantSpan(tagConstantSpan),
      _defaultValueType(std::move(defaultValueType)),
      _defaultValue(std::move(defaultValueString)),
      _defaultValueSpan(defaultValueSpan)
{
    // They are either both null or both non-null.
    assert((_defaultValueType && _defaultValue) || (!_defaultValueType && !_defaultValue));
}

// ----------------------------------------------------------------------
// Unit
// ----------------------------------------------------------------------

UnitPtr
Slice::Unit::createUnit(string languageName, UnitOptions options)
{
    return make_shared<Unit>(std::move(languageName), std::move(options));
}

string
Slice::Unit::languageName() const
{
    return _languageName;
}

string
Slice::Unit::defaultMappedName(const Contained& contained) const
{
    if (_defaultMappedName)
    {
        return _defaultMappedName(contained);
    }
    else
    {
        return contained.name();
    }
}

void
Slice::Unit::setDocComment(const string& comment)
{
    _currentDocComment = "";

    string::size_type end = 0;
    while (true)
    {
        string::size_type begin;
        if (end == 0)
        {
            // Skip past the initial whitespace.
            begin = comment.find_first_not_of(" \t\r\n*", end);
        }
        else
        {
            // Skip more whitespace but retain blank lines.
            begin = comment.find_first_not_of(" \t*", end);
        }

        if (begin == string::npos)
        {
            break;
        }

        end = comment.find('\n', begin);
        if (end != string::npos)
        {
            if (end + 1 > begin)
            {
                _currentDocComment += comment.substr(begin, end + 1 - begin);
            }
            ++end;
        }
        else
        {
            end = comment.find_last_not_of(" \t\r\n*");
            if (end != string::npos)
            {
                if (end + 1 > begin)
                {
                    _currentDocComment += comment.substr(begin, end + 1 - begin);
                }
            }
            break;
        }
    }
}

void
Slice::Unit::appendToDocComment(const string& comment)
{
    if (!_currentDocComment.empty())
    {
        _currentDocComment += '\n';
    }
    _currentDocComment += comment;
}

string
Slice::Unit::currentDocComment()
{
    string comment;
    comment.swap(_currentDocComment);
    return comment;
}

string
Slice::Unit::currentFile() const
{
    DefinitionContextPtr dc = currentDefinitionContext();
    if (dc)
    {
        return dc->filename();
    }
    else
    {
        return {};
    }
}

const string&
Slice::Unit::topLevelFile() const
{
    return _topLevelFile;
}

int
Slice::Unit::setCurrentFile(string currentFile, int lineNumber)
{
    assert(!currentFile.empty());

    // `currentFile` is the file being parsed, as reported by the MCPP preprocessor.
    // It may be an absolute or relative path.
    //
    // `resolvedFilename` is always an absolute path, computed from `currentFile` and the current definition context.
    string resolvedFilename;
    if (IceInternal::isAbsolutePath(currentFile))
    {
        resolvedFilename = currentFile;
        if (!IceInternal::fileExists(resolvedFilename))
        {
            // MCPP may report incorrect absolute paths when files are included using relative paths.

            // If the path is absolute but the file doesn't exist, treat it as relative to the current definition
            // context.
            DefinitionContextPtr dc = currentDefinitionContext();
            assert(dc);
            string previousDir = dirName(dc->resolvedFilename());

            vector<string> tokens1;
            vector<string> tokens2;

            IceInternal::splitString(previousDir, "/\\", tokens1);
            IceInternal::splitString(resolvedFilename, "/\\", tokens2);

            auto i1 = tokens1.begin();
            auto i2 = tokens2.begin();

            // Skip the common path elements.
            while (i1 != tokens1.end() && i2 != tokens2.end() && *i1 == *i2)
            {
                i1++;
                i2++;
            }

            // The remaining elements represent the path relative the current definition context.
            resolvedFilename = "";
            for (; i2 != tokens2.end(); ++i2)
            {
                resolvedFilename += "/" + *i2;
            }

            resolvedFilename = normalizePath(previousDir + resolvedFilename);
            currentFile = resolvedFilename;
        }
    }
    else
    {
        // Relative paths are interpreted relative to the current definition context, which corresponds to the file
        // currently being parsed.
        DefinitionContextPtr dc = currentDefinitionContext();
        assert(dc);
        resolvedFilename = normalizePath(Slice::dirName(dc->resolvedFilename()) + "/" + currentFile);
    }

    enum LineType
    {
        File,
        Push,
        Pop
    };

    LineType type = File;

    if (lineNumber == 0)
    {
        if (_currentIncludeLevel > 0 || currentFile != _topLevelFile)
        {
            type = Push;
        }
    }
    else
    {
        DefinitionContextPtr dc = currentDefinitionContext();
        if (dc != nullptr && !dc->filename().empty() && dc->filename() != currentFile)
        {
            type = Pop;
        }
    }

    switch (type)
    {
        case Push:
        {
            DefinitionContextPtr dc = currentDefinitionContext();
            if (dc && dc->seenDefinition())
            {
                // mcpp replaced the '#include' directive with a line directive, so only its line is known.
                error(
                    SourceSpan{dc->filename(), slice_lineno, 0, slice_lineno, 0},
                    "'#include' directives must come before any Slice definitions in a file");
            }

            if (++_currentIncludeLevel == 1)
            {
                if (find(_includeFiles.begin(), _includeFiles.end(), currentFile) == _includeFiles.end())
                {
                    _includeFiles.push_back(currentFile);
                }
            }
            pushDefinitionContext();
            _currentDocComment = "";
            break;
        }
        case Pop:
        {
            --_currentIncludeLevel;
            popDefinitionContext();
            _currentDocComment = "";
            break;
        }
        default:
        {
            break; // Do nothing
        }
    }

    if ((type == File && _allFiles.empty()) || type == Push)
    {
        // Either this is the first file being parsed, or we are pushing a new file onto the stack.

        DefinitionContextPtr dc = currentDefinitionContext();
        assert(dc);
        dc->setFilename(currentFile, resolvedFilename);
        _definitionContextMap.insert(make_pair(currentFile, dc));

        if (find(_allFiles.begin(), _allFiles.end(), resolvedFilename) == _allFiles.end())
        {
            _allFiles.push_back(resolvedFilename);
        }
    }

    return static_cast<int>(type);
}

int
Slice::Unit::currentIncludeLevel() const
{
    if (_all)
    {
        return 0;
    }
    else
    {
        return _currentIncludeLevel;
    }
}

void
Slice::Unit::addFileMetadata(MetadataList metadata, const SourceSpan& span)
{
    DefinitionContextPtr dc = currentDefinitionContext();
    assert(dc);
    if (dc->seenDefinition())
    {
        error(span, "file metadata must appear before any definitions");
    }
    else
    {
        dc->appendMetadata(std::move(metadata));
    }
}

void
Slice::Unit::setSeenDefinition()
{
    DefinitionContextPtr dc = currentDefinitionContext();
    assert(dc);
    dc->setSeenDefinition();
}

void
Slice::Unit::error(const SourceSpan& span, string_view message)
{
    _diagnosticHandler({Diagnostic::Severity::Error, span, string{message}});
    _errors++;
}

void
Slice::Unit::warning(const SourceSpan& span, WarningCategory category, string_view message) const
{
    DefinitionContextPtr dc = findDefinitionContext(span.filename);
    assert(dc);

    // Determine whether the warning should be ignored by checking for any 'suppress-warning' metadata in this context.
    if (!dc->isSuppressed(category))
    {
        _diagnosticHandler({Diagnostic::Severity::Warning, span, string{message}});
    }
}

ContainerPtr
Slice::Unit::currentContainer() const
{
    assert(!_containerStack.empty());
    return _containerStack.top();
}

void
Slice::Unit::pushContainer(const ContainerPtr& container)
{
    _containerStack.push(container);
}

void
Slice::Unit::popContainer()
{
    assert(!_containerStack.empty());
    _containerStack.pop();
}

DefinitionContextPtr
Slice::Unit::currentDefinitionContext() const
{
    DefinitionContextPtr dc;
    if (!_definitionContextStack.empty())
    {
        dc = _definitionContextStack.top();
    }
    return dc;
}

void
Slice::Unit::pushDefinitionContext()
{
    _definitionContextStack.push(make_shared<DefinitionContext>(_currentIncludeLevel));
}

void
Slice::Unit::popDefinitionContext()
{
    assert(!_definitionContextStack.empty());
    _definitionContextStack.pop();
}

DefinitionContextPtr
Slice::Unit::findDefinitionContext(string_view file) const
{
    auto p = _definitionContextMap.find(file);
    if (p != _definitionContextMap.end())
    {
        return p->second;
    }
    return nullptr;
}

void
Slice::Unit::addContent(const ContainedPtr& contained)
{
    assert(!contained->name().empty());
    string scoped = IceInternal::toLower(contained->scoped());
    _contentMap[scoped].push_back(contained);
}

ContainedList
Slice::Unit::findContents(const string& scopedName) const
{
    assert(!scopedName.empty());
    assert(scopedName[0] == ':');

    string name = IceInternal::toLower(scopedName);
    auto p = _contentMap.find(name);
    if (p != _contentMap.end())
    {
        return p->second;
    }
    else
    {
        return {};
    }
}

void
Slice::Unit::addTypeId(int32_t compactId, const string& typeId)
{
    _typeIds.insert(make_pair(compactId, typeId));
}

string
Slice::Unit::getTypeId(int32_t compactId) const
{
    auto p = _typeIds.find(compactId);
    if (p != _typeIds.end())
    {
        return p->second;
    }
    return {};
}

StringList
Slice::Unit::includeFiles() const
{
    return _includeFiles;
}

StringList
Slice::Unit::allFiles() const
{
    return _allFiles;
}

int
Slice::Unit::parse(const string& filename, FILE* file, bool debugMode)
{
    slice_debug = debugMode ? 1 : 0;
    slice__flex_debug = debugMode ? 1 : 0;

    assert(!Slice::currentUnit);
    Slice::currentUnit = this;

    _currentDocComment = "";
    _currentIncludeLevel = 0;
    _topLevelFile = fullPath(filename);
    pushContainer(shared_from_this());
    pushDefinitionContext();
    setCurrentFile(_topLevelFile, 0);

    slice_in = file;
    int status = slice_parse();
    if (_errors > 0)
    {
        status = EXIT_FAILURE;
    }

    if (status == EXIT_FAILURE)
    {
        while (!_containerStack.empty())
        {
            popContainer();
        }
        while (!_definitionContextStack.empty())
        {
            popDefinitionContext();
        }
    }
    else
    {
        assert(_containerStack.size() == 1);
        popContainer();
        assert(_definitionContextStack.size() == 1);
        popDefinitionContext();

        emitDeprecationWarningsFor(unit());
    }

    Slice::currentUnit = nullptr;
    return status;
}

void
Slice::Unit::destroy()
{
    // Unit has a pointer to each of the builtin types (since it logically owns them).
    // But each builtin also keeps a pointer to the builtin that created them.
    // We need to break this cycle.
    for (auto& builtin : _builtins)
    {
        builtin.second->destroy();
    }
    destroyContents();

    _contentMap.clear();
    _builtins.clear();
}

void
Slice::Unit::visit(ParserVisitor* visitor)
{
    auto self = static_pointer_cast<Unit>(shared_from_this());
    if (visitor->visitUnitStart(self))
    {
        visitContents(visitor);
        visitor->visitUnitEnd(self);
    }
}

UnitPtr
Slice::Unit::unit() const
{
    ContainerPtr self = const_cast<Unit*>(this)->shared_from_this();
    return dynamic_pointer_cast<Unit>(self);
}

int
Slice::Unit::getStatus() const
{
    return (_errors > 0 ? EXIT_FAILURE : EXIT_SUCCESS);
}

BuiltinPtr
Slice::Unit::createBuiltin(Builtin::Kind kind)
{
    auto p = _builtins.find(kind);
    if (p != _builtins.end())
    {
        return p->second;
    }
    auto builtin = make_shared<Builtin>(static_pointer_cast<Unit>(shared_from_this()), kind);
    _builtins.insert(make_pair(kind, builtin));
    return builtin;
}

void
Slice::Unit::addTopLevelModule(const string& file, const string& module)
{
    auto i = _fileTopLevelModules.find(file);
    if (i == _fileTopLevelModules.end())
    {
        set<string> modules;
        modules.insert(module);
        _fileTopLevelModules.insert(make_pair(file, modules));
    }
    else
    {
        i->second.insert(module);
    }
}

set<string>
Slice::Unit::getTopLevelModules(const string& file) const
{
    auto i = _fileTopLevelModules.find(file);
    if (i == _fileTopLevelModules.end())
    {
        return {};
    }
    else
    {
        return i->second;
    }
}

Slice::Unit::Unit(string languageName, UnitOptions options)
    : _languageName(std::move(languageName)),
      _all(options.all),
      _defaultMappedName(std::move(options.defaultMappedName)),
      _diagnosticHandler(std::move(options.diagnosticHandler))
{
    if (!_languageName.empty())
    {
        assert(binary_search(&languages[0], &languages[sizeof(languages) / sizeof(*languages)], _languageName));
    }
}

// ----------------------------------------------------------------------
// CICompare
// ----------------------------------------------------------------------

bool
Slice::CICompare::operator()(const string& lhs, const string& rhs) const
{
    string::const_iterator p1 = lhs.begin();
    string::const_iterator p2 = rhs.begin();
    while (p1 != lhs.end() && p2 != rhs.end() &&
           ::tolower(static_cast<unsigned char>(*p1)) == ::tolower(static_cast<unsigned char>(*p2)))
    {
        ++p1;
        ++p2;
    }
    if (p1 == lhs.end() && p2 == rhs.end())
    {
        return false;
    }
    else if (p1 == lhs.end())
    {
        return true;
    }
    else if (p2 == rhs.end())
    {
        return false;
    }
    else
    {
        return ::tolower(static_cast<unsigned char>(*p1)) < ::tolower(static_cast<unsigned char>(*p2));
    }
}

// ----------------------------------------------------------------------
// DerivedToBaseCompare
// ----------------------------------------------------------------------

bool
Slice::DerivedToBaseCompare::operator()(const ExceptionPtr& lhs, const ExceptionPtr& rhs) const
{
    return rhs->isBaseOf(lhs);
}
