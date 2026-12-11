// Copyright (c) ZeroC, Inc.

// icefmt: ignore-file

module Test
{
    sequence<Fake> FooSequence;
    dictionary<Foo, Bar> FooBarDictionary;
    interface BarIntf extends Ping { void op(); }
    class BarClass1 extends Pong { long l; }
    struct FooStruct { Fake f; }

    // Optionals whose types use an undefined type.
    class BarClass2 { optional(1) FooSequence s; optional(2) FooBarDictionary d; optional(3) FooStruct st; }
    interface BazIntf { optional(1) FooSequence op(optional(2) FooBarDictionary d, optional(3) FooStruct st); }
}
