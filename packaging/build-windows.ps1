[CmdletBinding()]
param(
    [string]$QtPrefix = 'C:/Qt/6.11.1/msvc2022_64',
    [string]$Generator = 'Visual Studio 18 2026',
    [string]$CMake = 'cmake',
    [string]$MakeNsis = "${env:ProgramFiles(x86)}/NSIS/makensis.exe"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build/desktop'
$dist = Join-Path $root 'dist'
$stage = Join-Path $dist ('windows-stage-' + [guid]::NewGuid().ToString('N'))
$version = (Get-Content -LiteralPath (Join-Path $root 'version.txt') -Raw).Trim()

function Assert-Exit([string]$Step) {
    if ($LASTEXITCODE -ne 0) { throw "$Step failed with exit code $LASTEXITCODE" }
}

& $CMake -S $root -B $build -G $Generator -A x64 "-DCMAKE_PREFIX_PATH=$QtPrefix"
Assert-Exit 'CMake configuration'
& $CMake --build $build --config Release --parallel
Assert-Exit 'Desktop build'
& $CMake --install $build --config Release --prefix $stage
Assert-Exit 'Runtime deployment'

$files = Get-ChildItem -LiteralPath $stage -File -Recurse
if (!(Test-Path -LiteralPath (Join-Path $stage 'FreeRangeExplorer.exe')) -or
    !(Test-Path -LiteralPath (Join-Path $stage 'version.txt'))) {
    throw 'The stage is missing the executable or launcher version file.'
}
$remove = Join-Path $build ('remove-installed-' + [guid]::NewGuid().ToString('N') + '.nsh')
$generated = foreach ($file in $files) {
    $relative = $file.FullName.Substring($stage.Length + 1)
    '    Delete "$INSTDIR\' + $relative.Replace('$', '$$') + '"'
}
$generated += Get-ChildItem -LiteralPath $stage -Directory -Recurse |
    Sort-Object { $_.FullName.Length } -Descending | ForEach-Object {
        $relative = $_.FullName.Substring($stage.Length + 1)
        '    RMDir "$INSTDIR\' + $relative.Replace('$', '$$') + '"'
    }
[IO.File]::WriteAllLines($remove, [string[]]$generated, [Text.UTF8Encoding]::new($false))
try {
    $output = Join-Path $dist "FreeRangeExplorer-$version-win-x64-setup.exe"
    & $MakeNsis "/DSTAGE=$stage" "/DVERSION=$version" "/DOUTPUT=$output" "/DREMOVE_LIST=$remove" (Join-Path $PSScriptRoot 'FreeRangeExplorer.nsi')
    Assert-Exit 'Installer build'
} finally {
    Remove-Item -LiteralPath $remove
}
Write-Output "Installer: $output"
Write-Output "Portable desktop files: $stage"
