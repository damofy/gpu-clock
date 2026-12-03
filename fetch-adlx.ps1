$ErrorActionPreference = 'Stop'
$pin = '32b5a740d42295c5dfe9026b9f52683da0f3af91'
$expectedSha256 = '99850DDD58E3F5BBFDBE41C87248DA8D5394227EAA32B19AAD3206B4C3B2677C'
$include = Join-Path $PSScriptRoot 'build\adlx-include'
New-Item -ItemType Directory -Path $include -Force | Out-Null
$zip = Join-Path ([IO.Path]::GetTempPath()) ('jx3-gpu-clock-adlx-' + [Guid]::NewGuid().ToString('N') + '.zip')

try {
    $url = "https://codeload.github.com/GPUOpen-LibrariesAndSDKs/ADLX/zip/$pin"
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $zip -TimeoutSec 60
    $sha = [Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($zip)
    try {
        $actualSha256 = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '')
    } finally {
        $stream.Dispose()
        $sha.Dispose()
    }
    if ($actualSha256 -ne $expectedSha256) {
        throw 'The AMD ADLX SDK archive SHA-256 does not match the pinned archive.'
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($entry in $archive.Entries) {
            if ($entry.FullName -match '/SDK/Include/[A-Za-z0-9_]+\.h$') {
                [IO.Compression.ZipFileExtensions]::ExtractToFile(
                    $entry, (Join-Path $include $entry.Name), $true)
            }
        }
    } finally {
        $archive.Dispose()
    }
    if (!(Test-Path -LiteralPath (Join-Path $include 'ADLX.h')) -or
        !(Test-Path -LiteralPath (Join-Path $include 'IGPUManualGFXTuning.h'))) {
        throw 'The pinned AMD ADLX SDK headers were not found in the archive.'
    }
    [IO.File]::WriteAllText((Join-Path $include '.sdk-pin'), $pin)
} finally {
    if (Test-Path -LiteralPath $zip) {
        Remove-Item -LiteralPath $zip
    }
}
