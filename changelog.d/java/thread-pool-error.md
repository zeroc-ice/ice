- Fixed a bug where a server stopped accepting connections and reading requests after one of its thread pool threads
  got a `java.lang.Error`, such as an `OutOfMemoryError`. The thread pool now logs the error and keeps running.
