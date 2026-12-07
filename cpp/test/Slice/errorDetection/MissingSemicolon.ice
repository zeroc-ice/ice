// Copyright (c) ZeroC, Inc.

// icefmt: ignore-file

module Operations
{
    interface I
    {
        void op1();
        void op2()
    }
}

module DataMembers
{
    struct S
    {
        int x;
        int y
    }
}

// Below, a missing ';' is a syntax error at the next definition, and parsing resumes after that definition's ';'.

module Constants
{
    const int C1 = 1
    const int C2 = 2;
}

module Sequences
{
    sequence<int> Seq1
    sequence<int> Seq2;
}
