// Copyright (c) ZeroC, Inc.

// icefmt: ignore-file

module Test
{
    /// Test that operation specific tags don't work on non-operations.
    /// @param foo Not real.
    /// @deprecated This one is fine.
    /// @throws Exception never.
    /// @exception Exception synonym for @throws.
    /// @return Nothing because it's an @p enum.
    enum NotAnOperation {
        /// @see CommentDummy
        Okay,
        /// @see
        MissingLinkTarget,
        /// @see CommentDummy.
        EndsWithInvalidPeriod,
    }

    /// This is a test overview.
    /// @something This is an unknown comment tag which spans 1 line.
    /// @params This is an unknown comment tag, even though it starts with a known tag,
    ///     @throwss     Another unknown comment tag, which starts with a known tag.
    /// @deprecated: comment tags must be followed by whitespace, not colons.
    /// @see CommentDummy
    ///      But then we write a 2nd line, which isn't allowed for 'see' tags.
    /// @bad Another unknown comment tag, but this will span 2 lines.
    ///      This 2nd line should be ignored, but won't trigger another error.
    exception CommentDummy {}

    /// @deprecated Message1
    /// @deprecated Message2
    exception DerivedFromDummy extends CommentDummy {}

    /// Unterminated code-span: `
    /// Also an unterminated code-span: ``hello there`
    /// But this is not an unterminated code-span: \` because it's escaped.
    /// It's okay to have backticks inside of other backticks: ```` ``` `` ` `` ``` ````.
    exception SomeOtherException {}

    interface MyInterface
    {
        /// @param NoParam should give a no-matching-parameter warning.
        /// @return Nothing because it's void. Also @p param isn't a real parameter.
        /// @throws FakeException should give a not-an-exception warning.
        /// @throws CommentDummy should give a not-thrown-by-this-operation warning.
        void voidOp();

        /// We allow linking to out parameters like @p myOut
        /// @param value no warning, because this is a real parameter. @p
        /// @param value should give a duplicate-tag warning. But this is fine: @p value.
        /// @param namess should give a no-matching-parameter warning.
        /// @return Something because it's non-void.
        /// @return Should give a duplicate-tag warning.
        /// @throws DerivedFromDummy should give a warning despite being a sub-exception of `CommentDummy`.
        /// @throws CommentDummy should be fine, this matches the exception specification.
        /// @throws SomeOtherException should give a not-thrown-by-this-operation warning.
        /// @throws CommentDummy should give a duplicate-tag warning.
        string stringOp(string name, int value, out byte myOut) throws CommentDummy;

        /// This tests that doc-comment tags with named parameters can start on the line following the tag.
        /// @param param
        ///     It should be okay for the description of a parameter to start on the next line.
        /// @throws CommentDummy
        ///     It should be okay for the description of an exception to start on the next line.
        bool fullMultilineCommentTest(int param) throws CommentDummy;

        /// This tests that doc-comment tags with named parameters can span multiple lines.
        /// @param param It should be okay for the description of a parameter to start on one line,
        ///     and then continue onto the next line. Whitespace should be stripped correctly too.
        /// @throws CommentDummy It should be okay for the description of an exception to start on one line,
        ///     and then continue onto the next line. Whitespace should be stripped correctly too.
        bool splitMultilineCommentTest(int param) throws CommentDummy;

        /// This tests that doc-comment tags with no descriptions are accepted, without producing any warnings.
        /// @param param
        /// @param myOut
        /// @return
        /// @throws CommentDummy
        bool bareCommentTagTest(int param, out int myOut) throws CommentDummy;

        /// This tests that doc-comment tags which require a name, will emit a warning if the name is missing.
        /// @param
        /// @throws
        /// @exception
        void missingNameTest(int param) throws CommentDummy;

        /// This tests that exception lookup is done at module scope, so parameters/operations can't shadow the lookup.
        /// @throws SomeOtherException this should cause a warning, but not one about the exception not existing.
        void SomeOtherException(string someOtherException);
    }

    /// Unterminated link tag: {@link CommentDummy
    /// But whitespace around the identifier is fine: {@link CommentDummy }
    exception UnterminatedLink {}

    //
    // Test that warnings are reported on the line of the definition's name, not on the line of its opening brace.
    //
    /// @param foo Not real.
    struct StructBraceOnNextLine
    {
        int x;
    }

    /// @param foo Not real.
    class ClassBraceOnNextLine
    {
    }

    /// @param foo Not real.
    exception ExceptionBraceOnNextLine
    {
    }

    /// @param foo Not real.
    enum EnumBraceOnNextLine
    {
        Enumerator
    }

    /// @param foo Not real.
    interface InterfaceBraceOnNextLine
    {
    }
}
