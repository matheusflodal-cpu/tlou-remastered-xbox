#requires -Version 7.2
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference='Stop'
$dir=[IO.Path]::GetFullPath($Out)
New-Item -ItemType Directory -Path $dir -Force | Out-Null
$url='https://github.com/KhronosGroup/glslang/releases/download/16.5.0/glslang-16.5.0-windows-x86_64-release.zip'
$sha='06b71298b750268c127f2ee7ae0ef7525e2068120c6c8a3a08b2f58ca6f325ce'
$archive=Join-Path $dir 'glslang.zip'
Invoke-WebRequest -Uri $url -OutFile $archive -MaximumRedirection 5
if((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $sha) { throw 'glslang release hash mismatch' }
Expand-Archive -LiteralPath $archive -DestinationPath (Join-Path $dir 'tool') -Force
$compiler=Get-ChildItem -LiteralPath (Join-Path $dir 'tool') -Recurse -File -Filter 'glslang.exe' | Select-Object -First 1
if(!$compiler) { $compiler=Get-ChildItem -LiteralPath (Join-Path $dir 'tool') -Recurse -File -Filter 'glslangValidator.exe' | Select-Object -First 1 }
if(!$compiler) { throw 'Pinned shader compiler not found' }
$root=Split-Path $PSScriptRoot -Parent
$lines=@('#pragma once','#include <cstdint>')
$renderer=Join-Path (Split-Path $root -Parent) 'gow3_pc/gpu/shadps4/video_core/host_shaders'
$sources=@{ vert=(Join-Path $renderer 'fs_tri.vert'); frag=(Join-Path $root 'shaders/probe.frag'); copy=(Join-Path $renderer 'buffer_multi_copy.comp') }
foreach($stage in @('vert','frag','copy')) {
    $source=$sources[$stage]
    $spv=Join-Path $dir "probe.$stage.spv"
    & $compiler.FullName -V --target-env vulkan1.2 -o $spv $source
    if($LASTEXITCODE) { throw "Shader compilation failed: $stage" }
    $data=[IO.File]::ReadAllBytes($spv)
    if($data.Length -lt 20 -or ($data.Length % 4) -or [BitConverter]::ToUInt32($data,0) -ne 0x07230203) { throw "Invalid SPIR-V: $stage" }
    $words=for($i=0;$i -lt $data.Length;$i+=4) { '0x{0:x8}u' -f [BitConverter]::ToUInt32($data,$i) }
    $lines += "static constexpr uint32_t probe_${stage}_spv[] = { $($words -join ', ') };"
}
$lines | Set-Content -LiteralPath (Join-Path $dir 'probe_shaders.h') -Encoding ascii
