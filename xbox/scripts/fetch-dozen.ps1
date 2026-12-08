#requires -Version 7.2
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
# Public Cosmo alpha 6 UWP package, pinned by GitHub release asset SHA256.
# Only redistributable driver dependencies and their licenses are extracted.
$url = 'https://github.com/Cosmo/gow3_xbox/releases/download/alpha-1.0.26299.2139/GodOfWar3Launcher-1.0.26299.2139.zip'
$sha256 = '4a10f44a2a6463bc7037f193897dd141f5f38734be00753fe6ca6a80991068bc'
$outDir = [IO.Path]::GetFullPath($Out)
if (Test-Path -LiteralPath $outDir) { throw "Use a fresh output directory: $outDir" }
$temp = Join-Path ([IO.Path]::GetTempPath()) ('tlou-dozen-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $temp | Out-Null
Add-Type -AssemblyName System.IO.Compression
function Copy-Entry($entry,[string]$destination) {
    if ($entry.Length -le 0 -or $entry.Length -gt 128MB) { throw "Unexpected size: $($entry.FullName)" }
    $inputStream = $entry.Open()
    try {
        $outputStream = [IO.File]::Open($destination,[IO.FileMode]::CreateNew)
        try { $inputStream.CopyTo($outputStream) } finally { $outputStream.Dispose() }
    } finally { $inputStream.Dispose() }
}
function Assert-X64Dll([string]$file) {
    $bytes = [IO.File]::ReadAllBytes($file)
    if ($bytes.Length -lt 64 -or $bytes[0] -ne 0x4d -or $bytes[1] -ne 0x5a) { throw "Not a PE file: $file" }
    $offset = [BitConverter]::ToInt32($bytes,0x3c)
    if ($offset -lt 0 -or $offset -gt ($bytes.Length - 24) -or [BitConverter]::ToUInt32($bytes,$offset) -ne 0x4550) { throw "Invalid PE header: $file" }
    if ([BitConverter]::ToUInt16($bytes,$offset+4) -ne 0x8664 -or !([BitConverter]::ToUInt16($bytes,$offset+22) -band 0x2000)) { throw "Expected an x64 DLL: $file" }
}
try {
    $archive = Join-Path $temp 'release.zip'
    Invoke-WebRequest -Uri $url -OutFile $archive -MaximumRedirection 5
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $sha256) { throw 'Cosmo release SHA256 mismatch' }
    $outer = [IO.Compression.ZipFile]::OpenRead($archive)
    $appx = Join-Path $temp 'reference.appx'
    try {
        $matches = @($outer.Entries | Where-Object { $_.Name -match '^GodOfWar3Launcher_.+_x64\.appx$' })
        if ($matches.Count -ne 1) { throw 'Expected exactly one main x64 APPX in the pinned release' }
        Copy-Entry $matches[0] $appx
    } finally { $outer.Dispose() }
    $payload = Join-Path $temp 'payload'
    New-Item -ItemType Directory -Path (Join-Path $payload 'ThirdParty') -Force | Out-Null
    $inner = [IO.Compression.ZipFile]::OpenRead($appx)
    try {
        foreach ($name in @('vulkan_dzn.dll','dxil.dll','ThirdParty/Mesa-MIT.txt','ThirdParty/DXC-LICENCE-MIT.txt','ThirdParty/DXC-LICENSE-LLVM.txt','ThirdParty/DXC-LICENSE-MS.txt')) {
            $matches = @($inner.Entries | Where-Object { $_.FullName.Replace('\','/') -ceq $name })
            if ($matches.Count -ne 1) { throw "Missing or duplicate required file: $name" }
            Copy-Entry $matches[0] (Join-Path $payload $name)
        }
    } finally { $inner.Dispose() }
    Assert-X64Dll (Join-Path $payload 'vulkan_dzn.dll')
    Assert-X64Dll (Join-Path $payload 'dxil.dll')
    $dlls = Get-ChildItem -LiteralPath $payload -File -Filter '*.dll' | ForEach-Object {
        @{ name = $_.Name; sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant() }
    }
    @{
        source = $url
        source_sha256 = $sha256
        source_release = 'alpha-1.0.26299.2139'
        launcher_source_commit = 'fe8c66ed3a9bf151557c8f0af57009bdc955b042'
        mesa_source = 'https://github.com/Cosmo/mesa_ai_slop_version'
        mesa_binary_commit = 'not established from release metadata'
        dlls = @($dlls)
    } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $payload 'ThirdParty/Dozen-source.json') -Encoding utf8
    Move-Item -LiteralPath $payload -Destination $outDir
    Get-Content -LiteralPath (Join-Path $outDir 'ThirdParty/Dozen-source.json')
} finally {
    Remove-Item -LiteralPath $temp -Force -Recurse
}
