// Copyright (c) ZeroC, Inc.

pluginManagement {
    repositories {
        // The Plugin Portal redirects to Maven Central, which rate-limits shared CI runners, so Google's mirror of
        // Maven Central comes first.
        maven("https://maven-central.storage-download.googleapis.com/maven2/")
        gradlePluginPortal()
    }
}
