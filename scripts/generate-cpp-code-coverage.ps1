<#
.SYNOPSIS
Generates the code coverage data of the Ice C++ modules and executables, and of the Slice compilers, with
Microsoft.CodeCoverage.Console.

.DESCRIPTION
Builds the C++ source tree in the current working directory with coverage instrumentation, runs every Slice compiler
on every Slice file, runs the tests, and cleans the build. It writes the coverage data of the Ice modules and
executables to coverage\cpp, and that of the Slice compilers to coverage\slice, each in Cobertura format to
coverage.cobertura.xml and in lcov format to lcov.info. The Ice data also counts the header code that only the tests
use, but not the test code itself.

The Cobertura file reports the code of each module apart, and of each template instantiation in it. The lcov file
merges these copies, so each source line counts once, and is covered when any copy of it runs.

Run it from a Developer PowerShell for Visual Studio, so msbuild is on the PATH. Microsoft.CodeCoverage.Console ships
with Visual Studio Enterprise. Visual Studio opens the Cobertura file, and ReportGenerator turns the lcov file into
HTML.

.EXAMPLE
cd cpp; ..\scripts\generate-cpp-code-coverage.ps1
#>

$ErrorActionPreference = "Stop"

if (-not (Test-Path msbuild\ice.proj)) { throw "msbuild\ice.proj not found" }
if (-not (Test-Path allTests.py)) { throw "allTests.py not found" }

$vsPath = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$coverageConsole = "$vsPath\Common7\IDE\Extensions\Microsoft\CodeCoverage.Console"
if (-not (Test-Path $coverageConsole)) { throw "Microsoft.CodeCoverage.Console not found in $coverageConsole" }
$settings = "msbuild\coverage.runsettings"
# Each instrumented module reports to the collector of its session. The Slice compilers have their own, since they also
# compile some of the Ice sources.
$reports = "cpp", "slice"

Remove-Item coverage -Recurse -Force -ErrorAction SilentlyContinue
foreach ($report in $reports) { New-Item coverage\$report -ItemType Directory | Out-Null }

# The script changes PATH and LINK for its own steps, and puts them back for the shell that runs it.
$path = $env:PATH
$link = $env:LINK
try {
    Write-Host "Building with code coverage..."
    # Instrumentation rewrites the modules in place and needs them linked with /PROFILE, so the build starts clean.
    # link.exe reads extra options from the LINK environment variable.
    msbuild /m /p:Platform=x64 /p:Configuration=Debug /t:Clean msbuild\ice.proj
    if ($LASTEXITCODE -ne 0) { throw "msbuild clean failed" }
    $env:LINK = "/PROFILE"
    msbuild /m /p:Platform=x64 /p:Configuration=Debug msbuild\ice.proj
    if ($LASTEXITCODE -ne 0) { throw "msbuild build failed" }
    $env:LINK = $link

    Write-Host "Instrumenting..."
    # The instrumented modules load static_covrun64.dll from the PATH.
    $env:PATH = "$coverageConsole;$env:PATH"
    # bzip2 and libexpat are third-party DLLs.
    $modules = @(Get-ChildItem bin\x64\Debug\* -Include *.dll, *.exe -Exclude bzip2*.dll, libexpat*.dll)
    # The test executables and plugins instantiate header templates and inline functions that the Ice modules don't.
    # The runsettings leave out the test code itself.
    $modules += Get-ChildItem test -Recurse -Include *.dll, *.exe -Exclude bzip2*.dll, libexpat*.dll |
        Where-Object { $_.DirectoryName -like "*\x64\Debug" }
    foreach ($module in $modules) {
        $session = if ($module.Name -like "slice2*.exe") { "slice" } else { "cpp" }
        Microsoft.CodeCoverage.Console instrument --session-id $session --settings $settings --nologo $module.FullName
        if ($LASTEXITCODE -ne 0) { throw "instrumenting $($module.FullName) failed" }
    }

    Write-Host "Running tests..."
    # Instrumented modules report to the collector of their session, so the tests run as usual.
    foreach ($report in $reports) {
        Microsoft.CodeCoverage.Console collect --session-id $report --server-mode --background --settings $settings `
            --output coverage\$report\coverage.cobertura.xml --output-format cobertura --nologo
        if ($LASTEXITCODE -ne 0) { throw "starting the $report coverage collector failed" }
    }
    python ..\scripts\run-slice-compilers.py bin\x64\Debug
    $compilersExitCode = $LASTEXITCODE
    python allTests.py --all --workers=$env:NUMBER_OF_PROCESSORS --platform=x64 --config=Debug
    $testsExitCode = $LASTEXITCODE
    # Stop the collectors before reporting a failure, so they don't outlive the script.
    foreach ($report in $reports) {
        Microsoft.CodeCoverage.Console shutdown $report --nologo
        if ($LASTEXITCODE -ne 0) { throw "stopping the $report coverage collector failed" }
    }
    # The instrumented modules don't load without the coverage runtime, and MSBuild sees them as up to date.
    msbuild /m /p:Platform=x64 /p:Configuration=Debug /t:Clean msbuild\ice.proj
    if ($LASTEXITCODE -ne 0) { throw "msbuild clean failed" }
    if ($compilersExitCode -ne 0) { throw "running the Slice compilers failed" }
    if ($testsExitCode -ne 0) { throw "tests failed" }
}
finally {
    $env:PATH = $path
    $env:LINK = $link
}

Write-Host "Merging coverage data..."
# The Cobertura file has a class for each template instantiation in each module that compiles it, and ReportGenerator
# counts the lines of each class apart. The lcov file has a record for each source file instead, where a line counts
# once, as with llvm-cov. A method's instantiations share its first line, which keys it. Microsoft.CodeCoverage records
# whether a line ran, not how often, so each count is the number of copies that ran.
# The Slice compilers also compile some of the Ice sources. The Slice data leaves them out, except OutputUtil, which
# the compilers write their generated code with.
$sliceSources = "(^|[\\/])src[\\/](Slice[\\/]|slice2[a-z]+[\\/]|Ice[\\/]OutputUtil\.)"
foreach ($report in $reports) {
    $files = @{}
    foreach ($class in ([xml](Get-Content coverage\$report\coverage.cobertura.xml -Raw)).SelectNodes("//class")) {
        $filename = $class.GetAttribute("filename")
        if ($report -eq "slice" -and $filename -notmatch $sliceSources) { continue }
        if (-not $files.ContainsKey($filename)) {
            $files[$filename] = @{ Hits = @{}; Methods = @{}; MethodHits = @{} }
        }
        $file = $files[$filename]
        foreach ($line in $class.SelectNodes("lines/line")) {
            $file.Hits[[int]$line.GetAttribute("number")] += [long]$line.GetAttribute("hits")
        }
        foreach ($method in $class.SelectNodes("methods/method")) {
            $lines = $method.SelectNodes("lines/line")
            $first = [int]$lines[0].GetAttribute("number")
            $file.Methods[$first] = $class.GetAttribute("name") + "::" + $method.GetAttribute("name") +
                $method.GetAttribute("signature")
            # The first line of a flex or bison function can be a rule that didn't run, so any line counts.
            $ran = $method.SelectNodes("lines/line[@hits != '0']").Count -gt 0
            $file.MethodHits[$first] += [int]$ran
        }
    }
    $lcov = foreach ($filename in $files.Keys | Sort-Object) {
        $file = $files[$filename]
        $firstLines = $file.Methods.Keys | Sort-Object
        "SF:$filename"
        foreach ($first in $firstLines) { "FN:$first,$($file.Methods[$first])" }
        foreach ($first in $firstLines) { "FNDA:$($file.MethodHits[$first]),$($file.Methods[$first])" }
        foreach ($number in $file.Hits.Keys | Sort-Object) { "DA:$number,$($file.Hits[$number])" }
        "end_of_record"
    }
    Set-Content coverage\$report\lcov.info $lcov
}
Write-Host "Coverage data written to coverage\cpp and coverage\slice"
