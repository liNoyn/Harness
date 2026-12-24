# Makes the release files in dist/ from bin/ (build the targets first).
$ErrorActionPreference = 'Stop'
$root    = Split-Path $PSScriptRoot
$version = (Get-Content "$root\bin\Harness\manifest.json" -Raw | ConvertFrom-Json).version
$dist    = Join-Path $root 'dist'
$stage   = Join-Path $root 'build\package'
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $dist, $stage | Out-Null

function Pack([string] $name, [string] $folder) {
    $zip = Join-Path $dist "$name-$version.zip"
    if (Test-Path $zip) { Remove-Item $zip }
    # tar writes '/' in the names; Compress-Archive of PowerShell 5 writes '\'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C $stage $folder
    if ($LASTEXITCODE -ne 0) { throw "tar failed" }
    "{0}  {1}" -f (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower(), (Split-Path $zip -Leaf)
}

# Mods. No .pdb: it names folders of the machine it was built on.
$sums = foreach ($mod in 'Harness', 'KilnHarnessBridge', 'LHoloHarnessBridge') {
    if (-not (Test-Path "$root\bin\$mod\$mod.dll")) { Write-Warning "$mod is not built"; continue }
    New-Item -ItemType Directory "$stage\$mod" | Out-Null
    Copy-Item "$root\bin\$mod\$mod.dll", "$root\bin\$mod\manifest.json", "$root\LICENSE" "$stage\$mod"
    Pack $mod $mod
}

# For mod authors
$sdk = "$stage\Harness-SDK"
New-Item -ItemType Directory $sdk | Out-Null
Copy-Item "$root\include", "$root\examples", "$root\docs" $sdk -Recurse
Copy-Item "$root\README.md", "$root\README.ja.md", "$root\CHANGELOG.md", "$root\LICENSE" $sdk
$sums = @($sums) + (Pack 'Harness-SDK' 'Harness-SDK')

[IO.File]::WriteAllLines("$dist\SHA256SUMS.txt", $sums)
$sums
