# Builds the core and its tests with clang-cl alone (no game, no LeviLamina) and runs them.
# -Asan also looks for memory errors.
param([switch] $Asan)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$out  = Join-Path $root 'build\test-standalone'
if ($Asan) { $out += '-asan' }
New-Item -ItemType Directory -Force $out | Out-Null

$clang = (Get-Command clang-cl -ErrorAction SilentlyContinue).Source
if (-not $clang) { $clang = "$env:ProgramFiles\LLVM\bin\clang-cl.exe" }

$common = '/nologo', '/MD', '/O2', '/W4', '/WX', '/utf-8', '-Wno-missing-field-initializers',
          '/DNOMINMAX', '/DUNICODE', "/I$root\include", "/I$root\src"
if ($Asan) {
    $common += '-fsanitize=address', '/Zi'
    $clangRoot = Split-Path (Split-Path $clang)
    Get-ChildItem "$clangRoot\lib\clang" -Recurse -Filter 'clang_rt.asan_dynamic-x86_64.dll' |
        Select-Object -First 1 | Copy-Item -Destination $out
}
function Build([string[]] $options) {
    & $clang @common @options
    if ($LASTEXITCODE -ne 0) { throw "clang-cl failed ($LASTEXITCODE)" }
}

Push-Location $out
try {
    Build ('/std:c++20', '/EHsc', '/LD', "$root\src\core\Hub.cpp", "$root\src\core\Api.cpp", "$root\tests\TestHost.cpp", '/Fe:Harness.dll')
    Build ('/std:c11', '/LD', "$root\tests\peer_c.c", "$root\tests\portable_c11.c", "$root\examples\PureCStarter.c", '/Fe:PeerC.dll')
    Build ('/std:c++20', '/EHsc', "$root\tests\main.cpp", '/Fe:HarnessTests.exe')
    .\HarnessTests.exe
    if ($LASTEXITCODE -ne 0) { throw "tests failed ($LASTEXITCODE)" }
} finally { Pop-Location }
