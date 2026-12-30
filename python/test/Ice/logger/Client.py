#!/usr/bin/env python3

# Copyright (c) ZeroC, Inc.

import sys

from TestHelper import TestHelper, test

import Ice


class TestLogger(Ice.Logger):
    """A logger that records the messages it receives."""

    def __init__(self, prefix: str = ""):
        self._prefix = prefix
        self.messages: list[str] = []

    def print(self, message: str):
        self.messages.append(f"print: {message}")

    def trace(self, category: str, message: str):
        self.messages.append(f"trace: {category}: {message}")

    def warning(self, message: str):
        self.messages.append(f"warning: {message}")

    def error(self, message: str):
        self.messages.append(f"error: {message}")

    def getPrefix(self) -> str:
        return self._prefix

    def cloneWithPrefix(self, prefix: str) -> Ice.Logger:
        return TestLogger(prefix)


class RaisingLogger(TestLogger):
    def warning(self, message: str):
        raise RuntimeError(message)


def createInitDataWithUnusedProperty(logger: Ice.Logger) -> Ice.InitializationData:
    """Creates initialization data for a communicator that logs a warning to logger when it's destroyed."""
    properties = Ice.createProperties()
    properties.setProperty("Ice.Warn.UnusedProperties", "1")
    properties.setProperty("Test.Unused", "1")
    return Ice.InitializationData(properties=properties, logger=logger)


class Client(TestHelper):
    def run(self, args: list[str]) -> None:
        sys.stdout.write("testing Python logger... ")
        sys.stdout.flush()
        logger = TestLogger()
        with Ice.Communicator(initData=createInitDataWithUnusedProperty(logger)) as communicator:
            test(communicator.getLogger() is logger)
        test(logger.messages == ["warning: The following properties were set but never read:\n    Test.Unused"])
        print("ok")

        sys.stdout.write("testing Python logger wrapped by the Logger admin facet... ")
        sys.stdout.flush()
        # The Logger admin facet wraps the communicator's logger in a C++ logger that forwards to the Python logger.
        logger = TestLogger("Test")
        properties = Ice.createProperties()
        properties.setProperty("Ice.Admin.Enabled", "1")
        with Ice.Communicator(initData=Ice.InitializationData(properties=properties, logger=logger)) as communicator:
            adminLogger = communicator.getLogger()
            test(adminLogger is not logger)
            adminLogger.print("print message")
            adminLogger.trace("Category", "trace message")
            adminLogger.warning("warning message")
            adminLogger.error("error message")
            test(
                logger.messages
                == [
                    "print: print message",
                    "trace: Category: trace message",
                    "warning: warning message",
                    "error: error message",
                ]
            )
            test(adminLogger.getPrefix() == "Test")
            clone = adminLogger.cloneWithPrefix("Clone")
            test(isinstance(clone, TestLogger))
            test(clone.getPrefix() == "Clone")
        print("ok")

        sys.stdout.write("testing Python logger that raises... ")
        sys.stdout.flush()
        logger = RaisingLogger()
        unraisables: list[sys.UnraisableHookArgs] = []
        sys.unraisablehook = unraisables.append
        try:
            with Ice.Communicator(initData=createInitDataWithUnusedProperty(logger)):
                pass
        finally:
            sys.unraisablehook = sys.__unraisablehook__
        test(len(unraisables) == 1)
        test(unraisables[0].object is logger)
        test(isinstance(unraisables[0].exc_value, RuntimeError))
        print("ok")

        sys.stdout.write("testing process logger... ")
        sys.stdout.flush()
        clone = Ice.getProcessLogger().cloneWithPrefix("Clone")
        test(clone.getPrefix() == "Clone")
        logger = TestLogger()
        Ice.setProcessLogger(logger)
        test(Ice.getProcessLogger() is logger)
        with Ice.Communicator() as communicator:
            test(communicator.getLogger() is logger)
        print("ok")
