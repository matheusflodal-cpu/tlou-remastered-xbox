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

# Original host-shader variants required by cache helper translation units.
# Same names and defines as video_core/host_shaders/CMakeLists.txt, Vulkan 1.2
# target instead of desktop 1.3. Keep generated headers outside the source tree.
$headerDir=Join-Path $dir 'video_core/host_shaders'
New-Item -ItemType Directory -Path $headerDir -Force | Out-Null
function Build-HostShader([string]$Source,[string]$Name,[string[]]$Defines=@()) {
    $spv=Join-Path $dir "$Name.spv"
    $options=@('-V','--target-env','vulkan1.2','-o',$spv)
    foreach($define in $Defines) { $options += "-D$define" }
    $options += (Join-Path $renderer $Source)
    & $compiler.FullName @options
    if($LASTEXITCODE) { throw "Host shader compilation failed: $Name" }
    $data=[IO.File]::ReadAllBytes($spv)
    if($data.Length -lt 20 -or ($data.Length % 4) -or [BitConverter]::ToUInt32($data,0) -ne 0x07230203) { throw "Invalid SPIR-V: $Name" }
    $words=for($i=0;$i -lt $data.Length;$i+=4) { '0x{0:x8}u' -f [BitConverter]::ToUInt32($data,$i) }
    $symbol=$Name.ToUpperInvariant()
    @('#pragma once','#include <cstdint>',"static constexpr uint32_t ${symbol}[] = { $($words -join ', ') };") |
        Set-Content -LiteralPath (Join-Path $headerDir "$Name.h") -Encoding ascii
}
Build-HostShader 'color_to_ms_depth.frag' 'color_to_ms_depth_frag'
Build-HostShader 'ms_image_blit.frag' 'ms_image_blit_frag'
Build-HostShader 'ms_image_blit.frag' 'ms_image_blit_msaa_frag' @('SRC_MSAA=1')
Build-HostShader 'fault_buffer_process.comp' 'fault_buffer_process_comp'
Build-HostShader 'fs_tri.vert' 'fs_tri_vert'
foreach($bpp in @(8,16,32,64,96,128)) {
    Build-HostShader 'tiling.comp' "tiling_micro_${bpp}_comp" @("BITS_PER_PIXEL=$bpp",'IS_MACRO_TILED=0')
    Build-HostShader 'tiling.comp' "tiling_macro_${bpp}_comp" @("BITS_PER_PIXEL=$bpp",'IS_MACRO_TILED=1')
}
