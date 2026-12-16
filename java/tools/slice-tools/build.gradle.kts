/*
 * Gradle build file for the Slice Tools plugin.
 */

val runningInCi = providers.environmentVariable("CI").isPresent

plugins {
    // Apply the Java Gradle Plugin Development plugin
    `java-gradle-plugin`
    `maven-publish`

    // Apply the Kotlin JVM plugin
    id("org.jetbrains.kotlin.jvm") version "2.1.0"

    // Code format parsing with Checkstyle
    id("checkstyle")

    // Automated code formatting based on Checkstyle with OpenRewrite
    id("org.openrewrite.rewrite") version "7.7.0"

    // Plugin publishing plugin
    id("com.gradle.plugin-publish") version "2.0.0"
}

repositories {
    google() // Required for AGP (Android Gradle Plugin)
    // Maven Central rate-limits shared CI runners, so Google's mirror of it comes first. Maven Central still serves
    // what the mirror doesn't have yet.
    maven("https://maven-central.storage-download.googleapis.com/maven2/")
    mavenCentral()
}

dependencies {
    compileOnly("com.android.tools.build:gradle:8.1.0")
    testImplementation("org.jetbrains.kotlin:kotlin-test-junit5")
    testRuntimeOnly("org.junit.platform:junit-platform-launcher")
}

// Plugin version management
val sliceToolsVersion: String by project
version = sliceToolsVersion
group = "com.zeroc"

gradlePlugin {
    website = "https://zeroc.com"
    vcsUrl = "https://github.com/zeroc-ice/ice"
    plugins {
        create("sliceTools") {
            id = "com.zeroc.slice-tools"
            displayName = "Slice Tools Gradle Plugin"
            description = "Generates Java code from Slice definitions and integrates with Java and Android Gradle builds."
            tags = listOf("slice", "ice", "zeroc")
            implementationClass = "com.zeroc.slice.tools.SliceToolsPlugin"
        }
    }
}

tasks.withType<Jar> {
    manifest {
        attributes(
            "Implementation-Version" to sliceToolsVersion
        )
    }
}

// Publishing
publishing {
    repositories {
        val mavenRepoUrl = findProperty("mavenRepository") as String? ?: System.getenv("MAVEN_REPOSITORY")

        if (!mavenRepoUrl.isNullOrBlank()) {
            maven {
                name = "sliceTools"
                url = uri(mavenRepoUrl)
                if (mavenRepoUrl.startsWith("http")) {
                    credentials {
                        username = findProperty("mavenUsername") as String? ?: System.getenv("MAVEN_USERNAME").orEmpty()
                        password = findProperty("mavenPassword") as String? ?: System.getenv("MAVEN_PASSWORD").orEmpty()
                    }
                }
            }
        }
    }
}

// Configure the functional test source set
val functionalTestSourceSet = sourceSets.create("functionalTest")

configurations["functionalTestImplementation"].extendsFrom(configurations["testImplementation"])
configurations["functionalTestRuntimeOnly"].extendsFrom(configurations["testRuntimeOnly"])

// Register functional test task
val functionalTest by tasks.registering(Test::class) {
    testClassesDirs = functionalTestSourceSet.output.classesDirs
    classpath = functionalTestSourceSet.runtimeClasspath
    useJUnitPlatform()
}

gradlePlugin.testSourceSets.add(functionalTestSourceSet)

// Ensure functional tests run as part of the `check` task
tasks.named<Task>("check") {
    dependsOn(functionalTest)
}

// Configure unit tests to use JUnit Jupiter
tasks.named<Test>("test") {
    useJUnitPlatform()
}

checkstyle {
    toolVersion = "10.21.4"

    // If we're running in CI, we want the build to fail if any warnings are emitted.
    // This doesn't affect what checkstyle emits, just whether it 'fails' or 'succeeds' from Gradle's perspective.
    if (runningInCi) {
        maxWarnings = 0
    }
}

tasks.withType<Checkstyle>().configureEach {
    // Ensure that running checkstyle multiple times always yields the same output. Otherwise, after an initial run,
    // the checkstyle task will be marked "UP TO DATE", and subsequent runs will skip over it.
    outputs.upToDateWhen { false }
    doNotTrackState("Always run Checkstyle")
}

rewrite {
    activeRecipe("com.zeroc.IceRewriteRecipes")
    activeStyle("com.zeroc.IceRewriteStyle")

    throwOnParseFailures = true
}

// Set whether or not 'rewriteDryRun' should be considered 'failed' when it would make changes.
tasks.named("rewriteDryRun").configure {
    rewrite.failOnDryRunResults = runningInCi
}
