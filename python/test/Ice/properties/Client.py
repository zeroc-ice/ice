#!/usr/bin/env python3
# Copyright (c) ZeroC, Inc.

import sys

from TestHelper import TestHelper, test

import Ice


class Client(TestHelper):
    def run(self, args: list[str]) -> None:
        sys.stdout.write("testing load properties from UTF-8 path... ")
        sys.stdout.flush()
        properties = Ice.createProperties()
        properties.load("./config/中国_client.config")
        test(properties.getIceProperty("Ice.Trace.Network") == "1")
        test(properties.getIceProperty("Ice.Trace.Protocol") == "1")
        test(properties.getProperty("Config.Path") == "./config/中国_client.config")
        test(properties.getIceProperty("Ice.ProgramName") == "PropertiesClient")
        print("ok")

        sys.stdout.write("testing using Ice.Config with multiple config files... ")
        sys.stdout.flush()
        properties = Ice.createProperties(["--Ice.Config=config/config.1, config/config.2, config/config.3"])
        test(properties.getProperty("Config1") == "Config1")
        test(properties.getProperty("Config2") == "Config2")
        test(properties.getProperty("Config3") == "Config3")
        print("ok")

        sys.stdout.write("testing configuration file escapes... ")
        sys.stdout.flush()
        properties = Ice.createProperties(["--Ice.Config=config/escapes.cfg"])

        props = {
            "Foo\tBar": "3",
            "Foo\\tBar": "4",
            "Escape\\ Space": "2",
            "Prop1": "1",
            "Prop2": "2",
            "Prop3": "3",
            "My Prop1": "1",
            "My Prop2": "2",
            "My.Prop1": "a property",
            "My.Prop2": "a     property",
            "My.Prop3": "  a     property  ",
            "My.Prop4": "  a     property  ",
            "My.Prop5": "a \\ property",
            "foo=bar": "1",
            "foo#bar": "2",
            "foo bar": "3",
            "A": "1",
            "B": "2 3 4",
            "C": "5=#6",
            "AServer": "\\\\server\\dir",
            "BServer": "\\server\\dir",
        }

        for k in props.keys():
            test(properties.getProperty(k) == props[k])
        print("ok")

        sys.stdout.write("testing ice properties with set default values...")
        sys.stdout.flush()
        properties = Ice.createProperties()

        toStringMode = properties.getIceProperty("Ice.ToStringMode")
        test(toStringMode == "Unicode")

        closeTimeout = properties.getIcePropertyAsInt("Ice.Connection.Client.CloseTimeout")
        test(closeTimeout == 10)

        retryIntervals = properties.getIcePropertyAsList("Ice.RetryIntervals")
        test(retryIntervals == ["0"])

        print("ok")

        sys.stdout.write("testing ice properties with unset default values...")
        sys.stdout.flush()
        properties = Ice.createProperties()

        stringValue = properties.getIceProperty("Ice.Admin.Router")
        test(stringValue == "")

        intValue = properties.getIcePropertyAsInt("Ice.Admin.Router")
        test(intValue == 0)

        listValue = properties.getIcePropertyAsList("Ice.Admin.Router")
        test(listValue == [])

        print("ok")

        sys.stdout.write("testing reading a property as a list... ")
        sys.stdout.flush()
        properties = Ice.createProperties()
        properties.setProperty("Test.List", "a, 'b c' d")
        test(properties.getPropertyAsList("Test.List") == ["a", "b c", "d"])
        test(properties.getPropertyAsList("Test.Unset") == [])
        test(properties.getPropertyAsListWithDefault("Test.List", ["x"]) == ["a", "b c", "d"])
        test(properties.getPropertyAsListWithDefault("Test.Unset", ["x", "y"]) == ["x", "y"])
        print("ok")

        sys.stdout.write("testing getPropertiesForPrefix and str(properties)... ")
        sys.stdout.flush()
        properties = Ice.createProperties()
        properties.setProperty("Foo.A", "1")
        properties.setProperty("Foo.B", "2")
        properties.setProperty("Bar", "3")
        test(properties.getPropertiesForPrefix("Foo.") == {"Foo.A": "1", "Foo.B": "2"})
        test(str(properties) == "Bar=3\nFoo.A=1\nFoo.B=2")
        print("ok")

        sys.stdout.write("testing command-line options... ")
        sys.stdout.flush()
        properties = Ice.createProperties()
        remaining = properties.parseIceCommandLineOptions(["--Ice.Trace.Network=3", "--Foo=Bar", "arg"])
        test(remaining == ["--Foo=Bar", "arg"])
        test(properties.getIceProperty("Ice.Trace.Network") == "3")
        test(properties.getCommandLineOptions() == ["--Ice.Trace.Network=3"])
        print("ok")

        sys.stdout.write("testing load properties exception... ")
        sys.stdout.flush()
        try:
            properties = Ice.createProperties()
            properties.load("./config/xxx_client.config")
            test(False)
        except Ice.LocalException as ex:
            test("error while accessing file './config/xxx_client.config'" in str(ex))
        print("ok")

        sys.stdout.write("testing that getting an unknown ice property throws an exception...")
        sys.stdout.flush()
        try:
            properties = Ice.createProperties()
            properties.getIceProperty("Ice.UnknownProperty")
            test(False)
        except Ice.PropertyException:
            pass
        print("ok")

        sys.stdout.write("testing that trying to read a non-numeric value as an int throws... ")
        sys.stdout.flush()

        properties = Ice.createProperties()
        properties.setProperty("Test", "foo")
        try:
            properties.getPropertyAsInt("Test")
            test(False)
        except Ice.PropertyException:
            pass
        print("ok")

        sys.stdout.write("testing Ice.ProgramName default... ")
        sys.stdout.flush()

        with Ice.initialize() as communicator:
            properties = communicator.getProperties()
            test(properties.getIceProperty("Ice.ProgramName") == "TestHelper.py")

        print("ok")
