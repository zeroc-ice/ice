// Copyright (c) ZeroC, Inc.

#ifndef SLICE_PARSER_H
#define SLICE_PARSER_H

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <stack>
#include <stdio.h>
#include <string>
#include <string_view>
#include <vector>

namespace Slice
{
    //
    // Format to use when marshaling a class instance.
    //
    enum FormatType
    {
        CompactFormat, // Minimal format.
        SlicedFormat   // Full format.
    };

    enum WarningCategory
    {
        All,
        Deprecated,
        InvalidMetadata,
        InvalidComment
    };

    class GrammarBase;
    class SyntaxTreeBase;
    class Metadata;
    class Type;
    class Builtin;
    class Contained;
    class Container;
    class Module;
    class ClassDecl;
    class ClassDef;
    class InterfaceDecl;
    class InterfaceDef;
    class Exception;
    class Struct;
    class Operation;
    class Parameter;
    class DataMember;
    class Sequence;
    class Dictionary;
    class Enum;
    class Enumerator;
    class Const;
    class Unit;

    using GrammarBasePtr = std::shared_ptr<GrammarBase>;
    using SyntaxTreeBasePtr = std::shared_ptr<SyntaxTreeBase>;
    using MetadataPtr = std::shared_ptr<Metadata>;
    using TypePtr = std::shared_ptr<Type>;
    using BuiltinPtr = std::shared_ptr<Builtin>;
    using ContainedPtr = std::shared_ptr<Contained>;
    using ContainerPtr = std::shared_ptr<Container>;
    using ModulePtr = std::shared_ptr<Module>;
    using ClassDeclPtr = std::shared_ptr<ClassDecl>;
    using ClassDefPtr = std::shared_ptr<ClassDef>;
    using InterfaceDeclPtr = std::shared_ptr<InterfaceDecl>;
    using InterfaceDefPtr = std::shared_ptr<InterfaceDef>;
    using ExceptionPtr = std::shared_ptr<Exception>;
    using StructPtr = std::shared_ptr<Struct>;
    using OperationPtr = std::shared_ptr<Operation>;
    using ParameterPtr = std::shared_ptr<Parameter>;
    using DataMemberPtr = std::shared_ptr<DataMember>;
    using SequencePtr = std::shared_ptr<Sequence>;
    using DictionaryPtr = std::shared_ptr<Dictionary>;
    using EnumPtr = std::shared_ptr<Enum>;
    using EnumeratorPtr = std::shared_ptr<Enumerator>;
    using ConstPtr = std::shared_ptr<Const>;
    using UnitPtr = std::shared_ptr<Unit>;

    using StringList = std::list<std::string>;
    using MetadataList = std::list<MetadataPtr>;
    using ContainedList = std::list<ContainedPtr>;
    using ModuleList = std::list<ModulePtr>;
    using InterfaceList = std::list<InterfaceDefPtr>;
    using ExceptionList = std::list<ExceptionPtr>;
    using EnumList = std::list<EnumPtr>;
    using OperationList = std::list<OperationPtr>;
    using DataMemberList = std::list<DataMemberPtr>;
    using ParameterList = std::list<ParameterPtr>;
    using EnumeratorList = std::list<EnumeratorPtr>;

    bool containedCompare(const ContainedPtr& lhs, const ContainedPtr& rhs);
    bool containedEqual(const ContainedPtr& lhs, const ContainedPtr& rhs);

    template<typename T> bool compareTag(const T& lhs, const T& rhs) { return lhs->tag() < rhs->tag(); }

    // ----------------------------------------------------------------------
    // CICompare -- function object to do case-insensitive string comparison.
    // ----------------------------------------------------------------------

    class CICompare
    {
    public:
        bool operator()(const std::string& lhs, const std::string& rhs) const;
    };

    // ----------------------------------------------------------------------
    // DerivedToBaseCompare -- function object to do sort exceptions into
    // most-derived to least-derived order.
    // ----------------------------------------------------------------------

    class DerivedToBaseCompare
    {
    public:
        bool operator()(const ExceptionPtr& lhs, const ExceptionPtr& rhs) const;
    };

    // ----------------------------------------------------------------------
    // ParserVisitor
    // ----------------------------------------------------------------------

    class ParserVisitor
    {
    public:
        virtual ~ParserVisitor() = default;
        virtual bool visitUnitStart(const UnitPtr& /*unit*/) { return true; }
        virtual void visitUnitEnd(const UnitPtr& /*unit*/) {}
        virtual bool visitModuleStart(const ModulePtr& /*module*/) { return true; }
        virtual void visitModuleEnd(const ModulePtr& /*module*/) {}
        virtual void visitClassDecl(const ClassDeclPtr& /*classDecl*/) {}
        virtual bool visitClassDefStart(const ClassDefPtr& /*classDef*/) { return true; }
        virtual void visitClassDefEnd(const ClassDefPtr& /*classDef*/) {}
        virtual void visitInterfaceDecl(const InterfaceDeclPtr& /*interfaceDecl*/) {}
        virtual bool visitInterfaceDefStart(const InterfaceDefPtr& /*interfaceDef*/) { return true; }
        virtual void visitInterfaceDefEnd(const InterfaceDefPtr& /*interfaceDef*/) {}
        virtual bool visitExceptionStart(const ExceptionPtr& /*exceptionDef*/) { return true; }
        virtual void visitExceptionEnd(const ExceptionPtr& /*exceptionDef*/) {}
        virtual bool visitStructStart(const StructPtr& /*structDef*/) { return true; }
        virtual void visitStructEnd(const StructPtr& /*structDef*/) {}
        virtual void visitOperation(const OperationPtr& /*operation*/) {}
        virtual void visitParameter(const ParameterPtr& /*parameter*/) {}
        virtual void visitDataMember(const DataMemberPtr& /*member*/) {}
        virtual void visitSequence(const SequencePtr& /*sequence*/) {}
        virtual void visitDictionary(const DictionaryPtr& /*dictionary*/) {}
        virtual void visitEnum(const EnumPtr& /*enumDef*/) {}
        virtual void visitConst(const ConstPtr& /*constDef*/) {}

        [[nodiscard]] virtual bool shouldVisitIncludedDefinitions() const { return false; }
    };

    // ----------------------------------------------------------------------
    // GrammarBase
    // ----------------------------------------------------------------------

    class GrammarBase
    {
    public:
        virtual ~GrammarBase() = default;
    };

    // ----------------------------------------------------------------------
    // SourceSpan
    // ----------------------------------------------------------------------

    /// A range of text in a Slice file. Lines are counted from 1. Columns are byte offsets within a line, counted
    /// from 0, and `lastColumn` is one past the last character of the range. Columns are measured after
    /// preprocessing, which replaces each run of spaces, tabs, and comments between two tokens with a single space.
    struct SourceSpan
    {
        std::string filename;
        int firstLine{0};
        int firstColumn{0};
        int lastLine{0};
        int lastColumn{0};
    };

    // ----------------------------------------------------------------------
    // Diagnostic
    // ----------------------------------------------------------------------

    /// An error or warning reported by the Slice preprocessor or parser.
    struct Diagnostic
    {
        enum class Severity
        {
            Error,
            Warning
        };

        Severity severity;

        /// The text the diagnostic is about. Its filename is empty when the diagnostic isn't about a file, and its
        /// lines are 0 when it isn't about a line.
        SourceSpan span;

        /// The diagnostic's message, which can be several lines.
        std::string message;
    };

    /// Receives the errors and warnings of the Slice preprocessor or parser.
    using DiagnosticHandler = std::function<void(const Diagnostic&)>;

    /// Writes @p diagnostic to standard error, as '<file>:<line>: <severity>: <message>'.
    void writeDiagnostic(const Diagnostic& diagnostic);

    // ----------------------------------------------------------------------
    // Metadata
    // ----------------------------------------------------------------------

    class Metadata final : public GrammarBase
    {
    public:
        Metadata(std::string rawMetadata, SourceSpan span);
        [[nodiscard]] const std::string& directive() const;
        [[nodiscard]] const std::string& arguments() const;

        /// Returns the span of the string literal this metadata was parsed from.
        [[nodiscard]] const SourceSpan& span() const;

        friend std::ostream& operator<<(std::ostream& out, const Metadata& metadata);

    private:
        std::string _directive;
        std::string _arguments;

        SourceSpan _span;
    };

    inline std::ostream& operator<<(std::ostream& ostr, const Metadata& metadata)
    {
        ostr << metadata._directive;
        if (!metadata._arguments.empty())
        {
            ostr << ":" << metadata._arguments;
        }
        return ostr;
    }

    // ----------------------------------------------------------------------
    // DefinitionContext
    // ----------------------------------------------------------------------

    class DefinitionContext final
    {
    public:
        DefinitionContext(int includeLevel);

        /// Returns the file name of the definition context, as reported by the preprocessor.
        /// This may be an absolute or relative path.
        ///
        /// @return A reference to the file name.
        [[nodiscard]] const std::string& filename() const;

        /// Returns the resolved file name of the definition context. This is always an absolute path.
        ///
        /// @return A reference to the resolved file name.
        [[nodiscard]] const std::string& resolvedFilename() const;
        [[nodiscard]] int includeLevel() const;
        [[nodiscard]] bool seenDefinition() const;

        void setFilename(std::string filename, std::string resolvedFilename);
        void setSeenDefinition();

        [[nodiscard]] const MetadataList& getMetadata() const;
        void setMetadata(MetadataList metadata);
        void appendMetadata(MetadataList metadata);
        [[nodiscard]] bool hasMetadata(std::string_view directive) const;
        [[nodiscard]] std::optional<std::string> getMetadataArgs(std::string_view directive) const;

        [[nodiscard]] bool isSuppressed(WarningCategory category) const;

    private:
        void initSuppressedWarnings();

        int _includeLevel;
        MetadataList _metadata;
        std::string _filename;
        std::string _resolvedFilename;
        bool _seenDefinition{false};
        std::set<WarningCategory> _suppressedWarnings;
    };
    using DefinitionContextPtr = std::shared_ptr<DefinitionContext>;

    // ----------------------------------------------------------------------
    // DocComment
    // ----------------------------------------------------------------------

    class DocCommentParser;

    class DocComment final
    {
    public:
        /// Returns an unparsed 'DocComment' instance containing the provided string.
        /// If the provided string is empty or only contains whitespace, this returns 'nullopt' instead.
        [[nodiscard]] static std::optional<DocComment> createUnparsed(const std::string& rawDocComment);

        [[nodiscard]] bool isDeprecated() const;
        [[nodiscard]] const StringList& deprecated() const;

        /// Contains all introductory lines up to the first tag.
        [[nodiscard]] const StringList& overview() const;
        /// Returns the contents of any '@remark' or '@remarks' tags.
        [[nodiscard]] const StringList& remarks() const;
        /// Targets of '@see' tags.
        [[nodiscard]] const StringList& seeAlso() const;

        /// Description of an operation's return value.
        [[nodiscard]] const StringList& returns() const;
        /// Parameter descriptions for an op. Key is parameter name.
        [[nodiscard]] const std::map<std::string, StringList>& parameters() const;
        /// Exception descriptions for an op. Key is exception name.
        [[nodiscard]] const std::map<std::string, StringList>& exceptions() const;

    private:
        friend class DocCommentParser;

        StringList _rawDocCommentLines;

        bool _isDeprecated{false};
        StringList _deprecated;
        StringList _overview;
        StringList _remarks;
        StringList _seeAlso;

        StringList _returns;
        std::map<std::string, StringList> _parameters;
        std::map<std::string, StringList> _exceptions;
    };

    // ----------------------------------------------------------------------
    // SyntaxTreeBase
    // ----------------------------------------------------------------------

    class SyntaxTreeBase : public GrammarBase
    {
    public:
        [[nodiscard]] virtual UnitPtr unit() const = 0;
    };

    // ----------------------------------------------------------------------
    // Type
    // ----------------------------------------------------------------------

    class Type : public virtual SyntaxTreeBase
    {
    public:
        [[nodiscard]] virtual bool isClassType() const;
        [[nodiscard]] virtual bool usesClasses() const;
        [[nodiscard]] virtual size_t minWireSize() const = 0;
        [[nodiscard]] virtual std::string getOptionalFormat() const = 0;
        [[nodiscard]] virtual bool isVariableLength() const = 0;
    };

    // ----------------------------------------------------------------------
    // Builtin
    // ----------------------------------------------------------------------

    class Builtin final : public Type
    {
    public:
        enum Kind
        {
            KindByte,
            KindBool,
            KindShort,
            KindInt,
            KindLong,
            KindFloat,
            KindDouble,
            KindString,
            KindObjectProxy,
            KindValue
        };

        Builtin(UnitPtr unit, Kind kind);
        void destroy();
        [[nodiscard]] UnitPtr unit() const final;

        [[nodiscard]] bool isClassType() const final;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;

        [[nodiscard]] bool isNumericType() const;
        [[nodiscard]] bool isIntegralType() const;

        [[nodiscard]] Kind kind() const;
        [[nodiscard]] std::string kindAsString() const;
        static std::optional<Kind> kindFromString(std::string_view str);

        // NOLINTNEXTLINE(cert-err58-cpp)
        inline static const std::array<std::string, 10> builtinTable =
            {"byte", "bool", "short", "int", "long", "float", "double", "string", "Object*", "Value"};

    private:
        const Kind _kind;
        UnitPtr _unit;
    };

    // ----------------------------------------------------------------------
    // Contained
    // ----------------------------------------------------------------------

    class Contained : public virtual SyntaxTreeBase
    {
    public:
        virtual void destroy() {}
        [[nodiscard]] ContainerPtr container() const;
        [[nodiscard]] bool isTopLevel() const;
        [[nodiscard]] virtual ModulePtr getTopLevelModule() const;

        // Functions for getting the Slice name of an element.

        /// Returns the Slice identifier of this element.
        [[nodiscard]] std::string name() const;

        /// Returns the Slice scope that this element is contained within (with a trailing '::').
        [[nodiscard]] std::string scope() const;

        /// Returns the fully-scoped Slice identifier of this element (equivalent to `scope() + name()`).
        [[nodiscard]] std::string scoped() const;

        // Functions for getting the mapped name of an element.

        /// Returns the mapped identifier that this element will use in the target language.
        [[nodiscard]] std::string mappedName() const;

        /// Returns the mapped name for this element in the target language if it has been customized with the
        /// 'lang:name' metadata, or `nullopt` if it doesn't have a custom name.
        [[nodiscard]] std::optional<std::string> customMappedName() const;

        /// Returns the mapped fully-scoped identifier that this element will use in the target language.
        /// @param separator This string will be used to separate scope segments.
        /// @param leading If true, the returned string will have a leading `separator` (defaults to false).
        /// @remark Equivalent to `mappedScope(separator, leading) + mappedName()`.
        [[nodiscard]] std::string mappedScoped(const std::string& separator, bool leading = false) const;

        /// Returns the mapped scope in which this element will be generated in the target language.
        /// @param separator This string will be used to separate scope segments.
        /// @param leading If true, the returned string will have a leading `separator` (defaults to false).
        [[nodiscard]] std::string mappedScope(const std::string& separator, bool leading = false) const;

        // Functions to get information about where a Slice element was defined at.

        [[nodiscard]] const std::string& file() const;
        /// Returns the span of this element's name.
        [[nodiscard]] const SourceSpan& span() const;

        [[nodiscard]] const std::optional<DocComment>& docComment() const;

        [[nodiscard]] int includeLevel() const;
        [[nodiscard]] DefinitionContextPtr definitionContext() const;
        [[nodiscard]] UnitPtr unit() const final;

        [[nodiscard]] virtual const MetadataList& getMetadata() const;
        virtual void setMetadata(MetadataList metadata);
        virtual void appendMetadata(MetadataList metadata);
        [[nodiscard]] bool hasMetadata(std::string_view directive) const;
        [[nodiscard]] std::optional<std::string> getMetadataArgs(std::string_view directive) const;

        [[nodiscard]] std::optional<FormatType> parseFormatMetadata() const;

        /// Returns true if this item is deprecated, due to the presence of 'deprecated' metadata.
        /// @return `true` if this item has 'deprecated' metadata on it, `false` otherwise.
        [[nodiscard]] bool isDeprecated() const;

        /// If this item is deprecated, return its deprecation message (if present).
        /// This is the string argument that can be optionally provided with 'deprecated' metadata.
        /// @return The message provided to the 'deprecated' metadata, if present.
        [[nodiscard]] std::optional<std::string> getDeprecationReason() const;

        virtual void visit(ParserVisitor* visitor) = 0;
        [[nodiscard]] virtual std::string kindOf() const = 0;

    protected:
        friend class DocCommentParser;

        Contained(const ContainerPtr& container, std::string name, SourceSpan span);

        ContainerPtr _container;
        std::string _name;
        SourceSpan _span;
        std::optional<DocComment> _docComment;
        int _includeLevel;
        DefinitionContextPtr _definitionContext;
        MetadataList _metadata;
    };

    // ----------------------------------------------------------------------
    // Container
    // ----------------------------------------------------------------------

    class Container : public virtual SyntaxTreeBase, public std::enable_shared_from_this<Container>
    {
    public:
        void destroyContents();
        ModulePtr createModule(const std::string& name, const SourceSpan& span, bool nestedSyntax);
        [[nodiscard]] ClassDefPtr createClassDef(
            const std::string& name,
            const SourceSpan& span,
            std::int32_t id,
            ContainedPtr idConstant,
            const SourceSpan& idConstantSpan,
            const ClassDefPtr& base,
            const SourceSpan& baseSpan);
        [[nodiscard]] ClassDeclPtr createClassDecl(const std::string& name, const SourceSpan& span);
        [[nodiscard]] InterfaceDefPtr createInterfaceDef(
            const std::string& name,
            const SourceSpan& span,
            const InterfaceList& bases,
            std::vector<SourceSpan> baseSpans);
        [[nodiscard]] InterfaceDeclPtr createInterfaceDecl(const std::string& name, const SourceSpan& span);
        [[nodiscard]] ExceptionPtr createException(
            const std::string& name,
            const SourceSpan& span,
            const ExceptionPtr& base,
            const SourceSpan& baseSpan);
        [[nodiscard]] StructPtr createStruct(const std::string& name, const SourceSpan& span);
        [[nodiscard]] SequencePtr createSequence(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& type,
            const SourceSpan& typeSpan,
            MetadataList metadata);
        [[nodiscard]] DictionaryPtr createDictionary(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& keyType,
            const SourceSpan& keyTypeSpan,
            MetadataList keyMetadata,
            const TypePtr& valueType,
            const SourceSpan& valueTypeSpan,
            MetadataList valueMetadata);
        [[nodiscard]] EnumPtr createEnum(const std::string& name, const SourceSpan& span);
        [[nodiscard]] ConstPtr createConst(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& constType,
            const SourceSpan& typeSpan,
            MetadataList metadata,
            const SyntaxTreeBasePtr& valueType,
            const std::string& value,
            const SourceSpan& valueSpan);
        // The lookup functions report an error at `span` or `errorSpan` when they find nothing suitable; a null
        // `errorSpan` reports nothing.
        [[nodiscard]] TypePtr lookupType(const std::string& identifier, const SourceSpan& span);
        [[nodiscard]] TypePtr
        lookupTypeNoBuiltin(const std::string& identifier, const SourceSpan* errorSpan, bool ignoreUndefined = false);
        [[nodiscard]] ContainedList lookupContained(const std::string& identifier, const SourceSpan* errorSpan);
        [[nodiscard]] InterfaceDefPtr lookupInterfaceDef(const std::string& identifier, const SourceSpan& span);
        [[nodiscard]] ExceptionPtr lookupException(const std::string& identifier, const SourceSpan* errorSpan);
        [[nodiscard]] ModuleList modules() const;
        [[nodiscard]] InterfaceList interfaces() const;
        [[nodiscard]] EnumList enums() const;
        [[nodiscard]] EnumeratorList enumerators() const;
        [[nodiscard]] EnumeratorList enumerators(const std::string& identifier) const;
        [[nodiscard]] ContainedList contents() const;
        void visitContents(ParserVisitor* visitor);

        /// Reports an error when a Slice definition would retroactively change the meaning of an identifier.
        /// For example:
        /// ```
        /// module Outer {
        ///     const int H = 12;
        ///     module Inner {
        ///         const int G = H;
        ///         class H {}       // error: retroactively changes the meaning of 'H'
        ///     }
        /// }
        /// ```
        /// Because the parser parses in order, the meaning of 'H' in 'Inner' is ordering dependent, which is not good.
        /// The user should disambiguate by qualifying the type-reference as 'Outer::H'.
        void checkHasChangedMeaning(const std::string& name, const SourceSpan& span, ContainedPtr namedThing = nullptr);

        /// Returns `false` if this container is the global scope (i.e. it's of type `Unit`), and `true` otherwise.
        /// If false, we emit an error message. So this function should only be called for types which cannot appear at
        /// global scope... so everything except for `Module`s.
        bool checkForGlobalDefinition(const char* definitionKindPlural, const SourceSpan& span);

        /// Returns true if this contains elements of the specified type.
        /// This check is recursive, so it will still return true even if the type is only contained indirectly.
        template<typename T> [[nodiscard]] bool contains() const
        {
            for (const auto& p : contents())
            {
                if (std::dynamic_pointer_cast<T>(p))
                {
                    return true;
                }
                ContainerPtr childContainer = std::dynamic_pointer_cast<Container>(p);
                if (childContainer && childContainer->contains<T>())
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string thisScope() const;

    protected:
        bool validateConstant(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& type,
            SyntaxTreeBasePtr& valueType,
            const std::string& valueString,
            const SourceSpan& valueSpan,
            bool isConstant);

        ContainedList _contents;
        std::map<std::string, ContainedPtr, CICompare> _introducedMap;
    };

    // ----------------------------------------------------------------------
    // Module
    // ----------------------------------------------------------------------

    class Module final : public Container, public Contained
    {
    public:
        Module(const ContainerPtr& container, const std::string& name, const SourceSpan& span, bool nestedSyntax);
        [[nodiscard]] std::string kindOf() const final;
        [[nodiscard]] ModulePtr getTopLevelModule() const final;
        void visit(ParserVisitor* visitor) final;
        void destroy() final;

        const bool usesNestedSyntax;
    };

    // ----------------------------------------------------------------------
    // ClassDecl
    // ----------------------------------------------------------------------

    class ClassDecl final : public Contained, public Type, public std::enable_shared_from_this<ClassDecl>
    {
    public:
        ClassDecl(const ContainerPtr& container, const std::string& name, const SourceSpan& span);
        void destroy() final;
        [[nodiscard]] ClassDefPtr definition() const;
        [[nodiscard]] bool isClassType() const final;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;
        void visit(ParserVisitor* visitor) final;
        [[nodiscard]] std::string kindOf() const final;

    private:
        friend class Container;

        ClassDefPtr _definition;
    };

    // ----------------------------------------------------------------------
    // ClassDef
    // ----------------------------------------------------------------------

    //
    // Note: For the purpose of this parser, a class definition is not
    // considered to be a type, but a class declaration is. And each class
    // definition has at least one class declaration (but not vice versa),
    // so if you need the class as a "type", use the
    // declaration() operation to navigate to the class declaration.
    //
    class ClassDef final : public Container, public Contained
    {
    public:
        ClassDef(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            std::int32_t id,
            ContainedPtr idConstant,
            const SourceSpan& idConstantSpan,
            ClassDefPtr base,
            const SourceSpan& baseSpan);
        void destroy() final;
        [[nodiscard]] DataMemberPtr createDataMember(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& type,
            const SourceSpan& typeSpan,
            bool isOptional,
            std::int32_t tag,
            ContainedPtr tagConstant,
            const SourceSpan& tagConstantSpan,
            SyntaxTreeBasePtr defaultValueType,
            std::optional<std::string> defaultValueString,
            const SourceSpan& defaultValueSpan);
        [[nodiscard]] ClassDeclPtr declaration() const;
        [[nodiscard]] ClassDefPtr base() const;

        /// Returns the span of the name of #base in this definition.
        [[nodiscard]] const SourceSpan& baseSpan() const;
        [[nodiscard]] DataMemberList dataMembers() const;
        [[nodiscard]] DataMemberList orderedOptionalDataMembers() const;
        [[nodiscard]] DataMemberList allDataMembers() const;
        [[nodiscard]] DataMemberList classDataMembers() const;
        void visit(ParserVisitor* visitor) final;
        [[nodiscard]] std::int32_t compactId() const;

        /// Returns the constant or enumerator that gives this class its compact ID, or nullptr when the compact ID is
        /// an integer literal or absent.
        [[nodiscard]] ContainedPtr compactIdConstant() const;

        /// Returns the span of the name of #compactIdConstant in this definition.
        [[nodiscard]] const SourceSpan& compactIdConstantSpan() const;
        [[nodiscard]] std::string kindOf() const final;

        // Class metadata is always stored on the underlying decl type, not the definition.
        // So we override these `xMetadata` functions to forward to `_declarations->xMetadata()` instead.
        [[nodiscard]] const MetadataList& getMetadata() const final;
        void setMetadata(MetadataList metadata) final;
        void appendMetadata(MetadataList metadata) final;

    private:
        friend class Container;

        ClassDeclPtr _declaration;
        ClassDefPtr _base;
        SourceSpan _baseSpan;
        std::int32_t _compactId;
        ContainedPtr _compactIdConstant;
        SourceSpan _compactIdConstantSpan;
    };

    // ----------------------------------------------------------------------
    // InterfaceDecl
    // ----------------------------------------------------------------------

    class InterfaceDecl final : public Contained, public Type, public std::enable_shared_from_this<InterfaceDecl>
    {
    public:
        InterfaceDecl(const ContainerPtr& container, const std::string& name, const SourceSpan& span);
        void destroy() final;
        [[nodiscard]] InterfaceDefPtr definition() const;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;
        void visit(ParserVisitor* visitor) final;
        [[nodiscard]] std::string kindOf() const final;

        static void checkBasesAreLegal(
            const std::string& name,
            const SourceSpan& span,
            const InterfaceList& bases,
            const UnitPtr& unit);

    private:
        friend class Container;

        InterfaceDefPtr _definition;

        using GraphPartitionList = std::list<InterfaceList>;
        using StringPartitionList = std::list<StringList>;

        static bool isInList(const GraphPartitionList& gpl, const InterfaceDefPtr& interfaceDef);

        static void addPartition(
            GraphPartitionList& partitions,
            const GraphPartitionList::reverse_iterator& tail,
            const InterfaceDefPtr& base);
        static StringPartitionList toStringPartitionList(const GraphPartitionList& partitions);
        static void checkPairIntersections(
            const StringPartitionList& stringPartitions,
            const std::string& name,
            const SourceSpan& span,
            const UnitPtr& unit);
    };

    // ----------------------------------------------------------------------
    // Operation
    // ----------------------------------------------------------------------

    class Operation final : public Container, public Contained
    {
    public:
        //
        // Note: The values of enumerators here *must* match the values for
        // enumerators of Ice::OperationMode in slice/Ice/OperationMode.ice!
        //
        enum Mode
        {
            Normal = 0,
            Idempotent = 2
        };

        Operation(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            TypePtr returnType,
            const SourceSpan& returnTypeSpan,
            bool returnIsOptional,
            std::int32_t returnTag,
            ContainedPtr returnTagConstant,
            const SourceSpan& returnTagConstantSpan,
            Mode mode);

        [[nodiscard]] InterfaceDefPtr parentInterface() const;
        [[nodiscard]] TypePtr returnType() const;

        /// Returns the span of the return type in this operation.
        [[nodiscard]] const SourceSpan& returnTypeSpan() const;

        [[nodiscard]] bool returnIsOptional() const;
        [[nodiscard]] std::int32_t returnTag() const;

        /// Returns the constant or enumerator that gives the return value its tag, or nullptr when the tag is an
        /// integer literal or absent.
        [[nodiscard]] ContainedPtr returnTagConstant() const;

        /// Returns the span of the name of #returnTagConstant in this operation.
        [[nodiscard]] const SourceSpan& returnTagConstantSpan() const;

        [[nodiscard]] Mode mode() const;
        [[nodiscard]] bool hasMarshaledResult() const;

        ParameterPtr createParameter(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& type,
            const SourceSpan& typeSpan,
            bool isOptional,
            std::int32_t tag,
            ContainedPtr tagConstant,
            const SourceSpan& tagConstantSpan);

        /// Returns all parameters of this operation.
        [[nodiscard]] ParameterList parameters() const;

        /// Returns a list of all this operation's in-parameters (all parameters not marked with 'out').
        [[nodiscard]] ParameterList inParameters() const;

        /// Returns all of this operation's in-parameters sorted in this order: '(required..., optional...)'.
        /// Required parameters are kept in definition order and optional parameters are sorted by tag.
        [[nodiscard]] ParameterList sortedInParameters() const;

        /// Returns a list of all this operation's out-parameters (all parameters marked with 'out').
        [[nodiscard]] ParameterList outParameters() const;

        /// Creates a temporary Parameter that represents this operation's return value.
        /// @param name The name of the return parameter.
        /// @return A dummy Parameter that represents this operation's return value, or nullptr if this operation is
        /// void.
        /// @remark The returned Parameter is not "saved" by this operation - it's completely ephemeral.
        /// The provided name is not checked for uniqueness: the caller must ensure it's unique enough for its purpose.
        /// Furthermore, there is no way to specify a lang:identifier metadata for this parameter, so the mapped
        /// parameter name is always the default (i.e., simply name).
        [[nodiscard]] ParameterPtr returnParameter(const std::string& name);

        /// Returns this operation's out parameters and return type sorted in this order: '(required..., optional...)'.
        /// If this operation's return type is non-void and non-optional, it is at the end of the 'required' list.
        /// Otherwise, required parameters are kept in definition order and optional parameters are sorted by tag.
        ///
        /// For convenience, non-void return types are represented by a dummy `Parameter` in this list.
        /// However it's important to note that it is not _actually_ a parameter.
        ///
        // Creating this temporary Parameter doesn't introduce cycles, since nothing from the AST points to it,
        // even if it points back into the AST. So it will be destroyed when the returned list goes out of scope.
        /// @param returnName The name of the return parameter. See #returnParameter for more details.
        /// @return A list of all this operation's out-parameters and return type, sorted in the order described above.
        [[nodiscard]] ParameterList sortedReturnAndOutParameters(const std::string& returnName);

        [[nodiscard]] ExceptionList throws() const;

        /// Returns the span of the name of each exception in the throws clause, in the order of #throws.
        [[nodiscard]] const std::vector<SourceSpan>& throwsSpans() const;

        /// @param exceptionSpans The span of the name of each exception, in the order of @p exceptions.
        /// @param span The span of the throws clause.
        void setExceptionList(
            const ExceptionList& exceptions,
            std::vector<SourceSpan> exceptionSpans,
            const SourceSpan& span);

        /// Returns true if this operation uses class types in any of its in parameters.
        [[nodiscard]] bool sendsClasses() const;

        /// Returns true if this operation uses class types in its return type, or any of its out parameters.
        [[nodiscard]] bool returnsClasses() const;

        /// Returns true if this operation has any out parameters, a non-void return type, or can throw any exceptions.
        [[nodiscard]] bool returnsData() const;

        /// Returns true if this operation has any out parameters or a non-void return type.
        [[nodiscard]] bool returnsAnyValues() const;

        /// Returns true if this operation's output parameters, plus any non-void return type, is greater than 1.
        [[nodiscard]] bool returnsMultipleValues() const;

        [[nodiscard]] bool sendsOptionals() const;
        [[nodiscard]] bool receivesOptionals() const;
        [[nodiscard]] std::optional<FormatType> format() const;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;
        void destroy() final;

    private:
        TypePtr _returnType;
        SourceSpan _returnTypeSpan;
        bool _returnIsOptional;
        std::int32_t _returnTag;
        ContainedPtr _returnTagConstant;
        SourceSpan _returnTagConstantSpan;
        ExceptionList _throws;
        std::vector<SourceSpan> _throwsSpans;
        Mode _mode;
    };

    // ----------------------------------------------------------------------
    // InterfaceDef
    // ----------------------------------------------------------------------

    //
    // Note: For the purpose of this parser, an interface definition is not
    // considered to be a type, but an interface declaration is. And each interface
    // definition has at least one interface declaration (but not vice versa),
    // so if you need the interface as a "type", use the
    // declaration() function to navigate to the interface declaration.
    //
    class InterfaceDef final : public Container, public Contained
    {
    public:
        InterfaceDef(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            InterfaceList bases,
            std::vector<SourceSpan> baseSpans);
        void destroy() final;
        OperationPtr createOperation(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& returnType,
            const SourceSpan& returnTypeSpan,
            bool isOptional,
            std::int32_t tag,
            ContainedPtr tagConstant,
            const SourceSpan& tagConstantSpan,
            Operation::Mode mode = Operation::Normal);

        [[nodiscard]] InterfaceDeclPtr declaration() const;
        [[nodiscard]] InterfaceList bases() const;

        /// Returns the span of the name of each base interface in this definition, in the order of #bases.
        [[nodiscard]] const std::vector<SourceSpan>& baseSpans() const;

        [[nodiscard]] InterfaceList allBases() const;
        [[nodiscard]] OperationList operations() const;
        [[nodiscard]] OperationList allOperations() const;
        [[nodiscard]] OperationList allInheritedOperations() const;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;

        // Returns the type IDs of all the interfaces in the inheritance tree, in alphabetical order.
        [[nodiscard]] StringList ids() const;

        // Interface metadata is always stored on the underlying decl type, not the definition.
        // So we override these `xMetadata` functions to forward to `_declarations->xMetadata()` instead.
        [[nodiscard]] const MetadataList& getMetadata() const final;
        void setMetadata(MetadataList metadata) final;
        void appendMetadata(MetadataList metadata) final;

    private:
        friend class Container;

        // Returns true if name does not collide with any base name; otherwise, false.
        bool checkBaseOperationNames(
            const std::string& name,
            const SourceSpan& span,
            const std::vector<std::string>& baseNames);

        InterfaceDeclPtr _declaration;
        InterfaceList _bases;
        std::vector<SourceSpan> _baseSpans;
    };

    // ----------------------------------------------------------------------
    // Exception
    // ----------------------------------------------------------------------
    class Exception final : public Container, public Contained
    {
    public:
        Exception(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            ExceptionPtr base,
            const SourceSpan& baseSpan);
        void destroy() final;
        [[nodiscard]] DataMemberPtr createDataMember(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& type,
            const SourceSpan& typeSpan,
            bool isOptional,
            std::int32_t tag,
            ContainedPtr tagConstant,
            const SourceSpan& tagConstantSpan,
            SyntaxTreeBasePtr defaultValueType,
            std::optional<std::string> defaultValueString,
            const SourceSpan& defaultValueSpan);
        [[nodiscard]] DataMemberList dataMembers() const;
        [[nodiscard]] DataMemberList orderedOptionalDataMembers() const;
        [[nodiscard]] DataMemberList allDataMembers() const;
        [[nodiscard]] DataMemberList classDataMembers() const;
        [[nodiscard]] ExceptionPtr base() const;

        /// Returns the span of the name of #base in this definition.
        [[nodiscard]] const SourceSpan& baseSpan() const;

        [[nodiscard]] ExceptionList allBases() const;
        [[nodiscard]] bool isBaseOf(const ExceptionPtr& otherException) const;
        [[nodiscard]] bool usesClasses() const;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;

    private:
        ExceptionPtr _base;
        SourceSpan _baseSpan;
    };

    // ----------------------------------------------------------------------
    // Struct
    // ----------------------------------------------------------------------

    class Struct final : public Container, public Contained, public Type
    {
    public:
        Struct(const ContainerPtr& container, const std::string& name, const SourceSpan& span);
        [[nodiscard]] DataMemberPtr createDataMember(
            const std::string& name,
            const SourceSpan& span,
            const TypePtr& type,
            const SourceSpan& typeSpan,
            SyntaxTreeBasePtr defaultValueType,
            std::optional<std::string> defaultValueString,
            const SourceSpan& defaultValueSpan);
        [[nodiscard]] DataMemberList dataMembers() const;
        [[nodiscard]] DataMemberList classDataMembers() const;
        [[nodiscard]] bool usesClasses() const final;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;
        void destroy() final;
    };

    // ----------------------------------------------------------------------
    // Sequence
    // ----------------------------------------------------------------------

    class Sequence final : public Contained, public Type, public std::enable_shared_from_this<Sequence>
    {
    public:
        Sequence(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            TypePtr type,
            const SourceSpan& typeSpan,
            MetadataList typeMetadata);
        [[nodiscard]] TypePtr type() const;

        /// Returns the span of the element type in this definition.
        [[nodiscard]] const SourceSpan& typeSpan() const;

        [[nodiscard]] MetadataList typeMetadata() const;
        void setTypeMetadata(MetadataList metadata);
        [[nodiscard]] bool usesClasses() const final;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;

    private:
        TypePtr _type;
        SourceSpan _typeSpan;
        MetadataList _typeMetadata;
    };

    // ----------------------------------------------------------------------
    // Dictionary
    // ----------------------------------------------------------------------

    class Dictionary final : public Contained, public Type, public std::enable_shared_from_this<Dictionary>
    {
    public:
        Dictionary(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            TypePtr keyType,
            const SourceSpan& keyTypeSpan,
            MetadataList keyMetadata,
            TypePtr valueType,
            const SourceSpan& valueTypeSpan,
            MetadataList valueMetadata);
        [[nodiscard]] TypePtr keyType() const;
        [[nodiscard]] TypePtr valueType() const;

        /// Returns the span of the key type in this definition.
        [[nodiscard]] const SourceSpan& keyTypeSpan() const;

        /// Returns the span of the value type in this definition.
        [[nodiscard]] const SourceSpan& valueTypeSpan() const;

        [[nodiscard]] MetadataList keyMetadata() const;
        [[nodiscard]] MetadataList valueMetadata() const;
        void setKeyMetadata(MetadataList metadata);
        void setValueMetadata(MetadataList metadata);
        [[nodiscard]] bool usesClasses() const final;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;

        static bool isLegalKeyType(const TypePtr& type);

    private:
        TypePtr _keyType;
        SourceSpan _keyTypeSpan;
        TypePtr _valueType;
        SourceSpan _valueTypeSpan;
        MetadataList _keyMetadata;
        MetadataList _valueMetadata;
    };

    // ----------------------------------------------------------------------
    // Enum
    // ----------------------------------------------------------------------

    class Enum final : public Container, public Contained, public Type
    {
    public:
        Enum(const ContainerPtr& container, const std::string& name, const SourceSpan& span);
        EnumeratorPtr createEnumerator(
            const std::string& name,
            const SourceSpan& span,
            std::optional<std::int32_t> explicitValue,
            ContainedPtr valueConstant,
            const SourceSpan& valueConstantSpan);
        [[nodiscard]] bool hasExplicitValues() const;
        [[nodiscard]] std::int32_t minValue() const;
        [[nodiscard]] std::int32_t maxValue() const;
        [[nodiscard]] size_t minWireSize() const final;
        [[nodiscard]] std::string getOptionalFormat() const final;
        [[nodiscard]] bool isVariableLength() const final;
        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;
        void destroy() final;

    private:
        bool _hasExplicitValues{false};
        std::int32_t _minValue{std::numeric_limits<std::int32_t>::max()};
        std::int32_t _maxValue{0};
        std::int32_t _lastValue{-1};
    };

    // ----------------------------------------------------------------------
    // Enumerator
    // ----------------------------------------------------------------------

    class Enumerator final : public Contained
    {
    public:
        Enumerator(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            std::int32_t value,
            ContainedPtr valueConstant,
            const SourceSpan& valueConstantSpan);
        [[nodiscard]] std::string kindOf() const final;
        [[nodiscard]] std::int32_t value() const;

        /// Returns the constant or enumerator that gives this enumerator its value, or nullptr when the value is an
        /// integer literal or implicit.
        [[nodiscard]] ContainedPtr valueConstant() const;

        /// Returns the span of the name of #valueConstant in this enumerator.
        [[nodiscard]] const SourceSpan& valueConstantSpan() const;

        void visit(ParserVisitor* visitor) final;

    private:
        std::int32_t _value;
        ContainedPtr _valueConstant;
        SourceSpan _valueConstantSpan;
    };

    // ----------------------------------------------------------------------
    // Const
    // ----------------------------------------------------------------------

    class Const final : public Contained, public std::enable_shared_from_this<Const>
    {
    public:
        Const(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            TypePtr type,
            const SourceSpan& typeSpan,
            MetadataList typeMetadata,
            SyntaxTreeBasePtr valueType,
            std::string valueString,
            const SourceSpan& valueSpan);
        [[nodiscard]] TypePtr type() const;

        /// Returns the span of the type in this definition.
        [[nodiscard]] const SourceSpan& typeSpan() const;

        [[nodiscard]] MetadataList typeMetadata() const;
        void setTypeMetadata(MetadataList metadata);
        [[nodiscard]] SyntaxTreeBasePtr valueType() const;
        [[nodiscard]] std::string value() const;

        /// Returns the span of the value in this definition.
        [[nodiscard]] const SourceSpan& valueSpan() const;

        [[nodiscard]] std::string kindOf() const final;
        void visit(ParserVisitor* visitor) final;

    private:
        TypePtr _type;
        SourceSpan _typeSpan;
        MetadataList _typeMetadata;
        SyntaxTreeBasePtr _valueType;
        std::string _value;
        SourceSpan _valueSpan;
    };

    // ----------------------------------------------------------------------
    // Parameter
    // ----------------------------------------------------------------------

    class Parameter final : public Contained, public std::enable_shared_from_this<Parameter>
    {
    public:
        Parameter(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            TypePtr type,
            const SourceSpan& typeSpan,
            bool isOptional,
            std::int32_t tag,
            ContainedPtr tagConstant,
            const SourceSpan& tagConstantSpan);
        [[nodiscard]] TypePtr type() const;

        /// Returns the span of the type in this parameter.
        [[nodiscard]] const SourceSpan& typeSpan() const;

        [[nodiscard]] bool isOutParam() const;
        void setIsOutParam();
        [[nodiscard]] bool isOptional() const;
        [[nodiscard]] std::int32_t tag() const;

        /// Returns the constant or enumerator that gives this parameter its tag, or nullptr when the tag is an integer
        /// literal or absent.
        [[nodiscard]] ContainedPtr tagConstant() const;

        /// Returns the span of the name of #tagConstant in this parameter.
        [[nodiscard]] const SourceSpan& tagConstantSpan() const;

        [[nodiscard]] std::string kindOf() const final;

        void visit(ParserVisitor* visitor) final;

    private:
        TypePtr _type;
        SourceSpan _typeSpan;
        bool _isOutParam{false};
        bool _optional;
        std::int32_t _tag;
        ContainedPtr _tagConstant;
        SourceSpan _tagConstantSpan;
    };

    // ----------------------------------------------------------------------
    // DataMember
    // ----------------------------------------------------------------------

    class DataMember final : public Contained, public std::enable_shared_from_this<DataMember>
    {
    public:
        DataMember(
            const ContainerPtr& container,
            const std::string& name,
            const SourceSpan& span,
            TypePtr type,
            const SourceSpan& typeSpan,
            bool isOptional,
            std::int32_t tag,
            ContainedPtr tagConstant,
            const SourceSpan& tagConstantSpan,
            SyntaxTreeBasePtr defaultValueType,
            std::optional<std::string> defaultValueString,
            const SourceSpan& defaultValueSpan);
        [[nodiscard]] TypePtr type() const;

        /// Returns the span of the type in this data member.
        [[nodiscard]] const SourceSpan& typeSpan() const;

        [[nodiscard]] bool isOptional() const;
        [[nodiscard]] std::int32_t tag() const;

        /// Returns the constant or enumerator that gives this data member its tag, or nullptr when the tag is an
        /// integer literal or absent.
        [[nodiscard]] ContainedPtr tagConstant() const;

        /// Returns the span of the name of #tagConstant in this data member.
        [[nodiscard]] const SourceSpan& tagConstantSpan() const;

        // defaultValue() and defaultValueType() are either both null (no default value) or both non-null.
        [[nodiscard]] std::optional<std::string> defaultValue() const;
        [[nodiscard]] SyntaxTreeBasePtr defaultValueType() const;

        /// Returns the span of the default value in this data member.
        [[nodiscard]] const SourceSpan& defaultValueSpan() const;

        [[nodiscard]] std::string kindOf() const final;

        void visit(ParserVisitor* visitor) final;

    private:
        TypePtr _type;
        SourceSpan _typeSpan;
        bool _optional;
        std::int32_t _tag;
        ContainedPtr _tagConstant;
        SourceSpan _tagConstantSpan;
        SyntaxTreeBasePtr _defaultValueType;
        std::optional<std::string> _defaultValue;
        SourceSpan _defaultValueSpan;
    };

    // ----------------------------------------------------------------------
    // Unit
    // ----------------------------------------------------------------------

    /// Options for creating a Unit.
    struct UnitOptions
    {
        /// When true, generate code for Slice definitions in included files.
        bool all{false};

        /// Provides a function that returns the default mapped name for a Contained element. nullptr, the default,
        /// is equivalent to using the element's Slice name as its mapped name.
        std::function<std::string(const Contained&)> defaultMappedName{nullptr};

        /// Receives each error and warning of the parser.
        DiagnosticHandler diagnosticHandler{writeDiagnostic};
    };

    class Unit final : public Container
    {
    public:
        static UnitPtr createUnit(std::string languageName, UnitOptions options = {});

        Unit(std::string languageName, UnitOptions options);

        [[nodiscard]] std::string languageName() const;
        [[nodiscard]] std::string defaultMappedName(const Contained& contained) const;

        /// Sets `_currentDocComment` to the provided string, erasing anything currently stored in it.
        /// @param comment The raw comment string. It can span multiple lines and include comment formatting characters
        ///     like '/**' and leading '*'. All such comment formatting will be removed by this function though.
        // Note that this is only called for JavaDoc style comments, where the comment is set in one-shot.
        void setDocComment(const std::string& comment);
        /// Appends the provided comment to `_currentDocComment` with a newline separator.
        /// @param comment The raw comment string. It shouldn't contain newlines, nor any comment formatting characters.
        ///     Unlike `setDocComment`, this function doesn't process the comment string in any way.
        // Note that this is only called for triple-slash style comments, where each line is added separately.
        void appendToDocComment(const std::string& comment);
        /// Returns the current doc-comment string. This function uses move semantics. After calling it, the currently
        /// stored doc-comment will be cleared. This string can span multiple lines, and won't include formatting like
        /// leading '///' or opening '/**' etc.
        std::string currentDocComment();

        [[nodiscard]] std::string currentFile() const;
        [[nodiscard]] const std::string& topLevelFile() const;

        int setCurrentFile(std::string currentFile, int lineNumber);
        [[nodiscard]] int currentIncludeLevel() const;

        void addFileMetadata(MetadataList metadata, const SourceSpan& span);

        void setSeenDefinition();

        void error(const SourceSpan& span, std::string_view message);
        void warning(const SourceSpan& span, WarningCategory category, std::string_view message) const;

        [[nodiscard]] ContainerPtr currentContainer() const;
        void pushContainer(const ContainerPtr& container);
        void popContainer();

        [[nodiscard]] DefinitionContextPtr currentDefinitionContext() const;

        /// Returns the definition context for the given file, or nullptr if none exists.
        /// This method only checks `DefinitionContext::filename` and does not consider
        /// `DefinitionContext::resolvedFilename`.
        ///
        /// @param file The file name to search for.
        /// @return A pointer to the matching definition context, or nullptr if not found.
        [[nodiscard]] DefinitionContextPtr findDefinitionContext(std::string_view file) const;

        void addContent(const ContainedPtr& contained);
        [[nodiscard]] ContainedList findContents(const std::string& scopedName) const;

        void addTypeId(std::int32_t compactId, const std::string& typeId);
        [[nodiscard]] std::string getTypeId(std::int32_t compactId) const;

        // Returns the path names of the files included directly by the top-level file.
        [[nodiscard]] StringList includeFiles() const;

        /// Returns the absolute paths of all files parsed by this unit.
        /// The first entry is the top-level file, followed by its direct and transitive dependencies in the order they
        /// were parsed.
        ///
        /// @return A list of absolute paths to the parsed files.
        [[nodiscard]] StringList allFiles() const;

        int parse(const std::string& filename, FILE* file, bool debugMode);

        void destroy();
        void visit(ParserVisitor* visitor);
        [[nodiscard]] UnitPtr unit() const final;

        /// Returns `EXIT_FAILURE` if 1 or more errors have been reported and `EXIT_SUCCESS` otherwise.
        [[nodiscard]] int getStatus() const;

        // Not const, as builtins are created on the fly. (Lazy initialization.)
        BuiltinPtr createBuiltin(Builtin::Kind kind);

        void addTopLevelModule(const std::string& file, const std::string& module);
        [[nodiscard]] std::set<std::string> getTopLevelModules(const std::string& file) const;

    private:
        void pushDefinitionContext();
        void popDefinitionContext();

        const std::string _languageName;
        bool _all;
        std::function<std::string(const Contained&)> _defaultMappedName;
        DiagnosticHandler _diagnosticHandler;
        int _errors{0};
        std::string _currentDocComment;
        int _currentIncludeLevel{0};
        std::string _topLevelFile;
        std::stack<DefinitionContextPtr> _definitionContextStack;
        StringList _includeFiles;
        std::stack<ContainerPtr> _containerStack;
        std::map<Builtin::Kind, BuiltinPtr> _builtins;
        std::map<std::string, ContainedList> _contentMap;
        std::map<std::string, DefinitionContextPtr, std::less<>> _definitionContextMap;
        std::map<std::int32_t, std::string> _typeIds;
        std::map<std::string, std::set<std::string>> _fileTopLevelModules;
        StringList _allFiles;
    };

    extern Unit* currentUnit; // The current parser for bison/flex
}

#endif
