#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Exe,
    [Parameter(Mandatory)][string]$Out,
    [switch]$VerifyOnHostedRunner,
    [string]$DozenPayload
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$exePath = (Resolve-Path -LiteralPath $Exe).Path
$outDir = [IO.Path]::GetFullPath($Out)
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$stage = Join-Path ([IO.Path]::GetTempPath()) ('tlou-probe-' + [guid]::NewGuid().ToString('N'))
$cert = $null
$trustPath = $null
if ($VerifyOnHostedRunner -and ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted')) {
    throw 'Automatic root trust is restricted to disposable GitHub-hosted runners.'
}
try {
    New-Item -ItemType Directory -Path (Join-Path $stage 'Assets') -Force | Out-Null
    Copy-Item -LiteralPath $exePath -Destination (Join-Path $stage 'tlou_uwp_probe.exe')
    Copy-Item -LiteralPath (Join-Path $root 'AppxManifest.xml') -Destination $stage
    Copy-Item -LiteralPath (Join-Path (Split-Path $root -Parent) 'LICENSE') -Destination (Join-Path $stage 'LICENSE.txt')
    if ($DozenPayload) {
        # Explicit trusted input only; no download of unverified DLLs.
        $payload = (Resolve-Path -LiteralPath $DozenPayload).Path
        foreach ($name in @('vulkan_dzn.dll','dxil.dll')) {
            $file = Join-Path $payload $name
            if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing Dozen dependency: $name" }
            Copy-Item -LiteralPath $file -Destination $stage
        }
        $licenses = Join-Path $payload 'ThirdParty'
        if (!(Test-Path -LiteralPath $licenses -PathType Container)) { throw 'Dozen and DXC license directory required' }
        foreach ($name in @('Mesa-MIT.txt','DXC-LICENCE-MIT.txt','DXC-LICENSE-LLVM.txt','DXC-LICENSE-MS.txt')) {
            if (!(Test-Path -LiteralPath (Join-Path $licenses $name) -PathType Leaf)) { throw "Missing license: $name" }
        }
        Copy-Item -LiteralPath $licenses -Destination $stage -Recurse
        Get-ChildItem -LiteralPath $payload -File -Filter '*.dll' | Get-FileHash -Algorithm SHA256 | Format-Table -AutoSize
    }
    Add-Type -AssemblyName System.Drawing
    foreach ($size in @(44,50,150)) {
        $name = switch ($size) { 44 {'Square44x44Logo.png'} 50 {'StoreLogo.png'} 150 {'Square150x150Logo.png'} }
        $bitmap = [Drawing.Bitmap]::new($size,$size)
        $g = [Drawing.Graphics]::FromImage($bitmap)
        try {
            $g.Clear([Drawing.Color]::FromArgb(24,24,24))
            $g.FillRectangle([Drawing.Brushes]::White,[int]($size*0.2),[int]($size*0.2),[int]($size*0.6),[int]($size*0.13))
            $g.FillRectangle([Drawing.Brushes]::White,[int]($size*0.43),[int]($size*0.2),[int]($size*0.14),[int]($size*0.6))
            $bitmap.Save((Join-Path $stage "Assets\$name"),[Drawing.Imaging.ImageFormat]::Png)
        } finally { $g.Dispose(); $bitmap.Dispose() }
    }
    $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    $sdk = Get-ChildItem -LiteralPath $kits -Directory |
        Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' -and (Test-Path (Join-Path $_.FullName 'x64\makeappx.exe')) -and (Test-Path (Join-Path $_.FullName 'x64\signtool.exe')) } |
        Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (!$sdk) { throw 'Windows SDK x64 packaging tools not found' }
    $makeappx = Join-Path $sdk.FullName 'x64\makeappx.exe'
    $signtool = Join-Path $sdk.FullName 'x64\signtool.exe'
    $package = Join-Path $outDir 'TLOU-Xbox-Probe-x64.appx'
    $cer = Join-Path $outDir 'TLOU-Xbox-Probe.cer'
    & $makeappx pack /d $stage /p $package /o
    if ($LASTEXITCODE) { throw 'MakeAppx failed' }
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=TLOU Xbox Probe' -CertStoreLocation 'Cert:\CurrentUser\My' -HashAlgorithm SHA256 -KeyExportPolicy NonExportable -NotAfter (Get-Date).AddDays(90)
    Export-Certificate -Cert $cert -FilePath $cer -Force | Out-Null
    & $signtool sign /fd SHA256 /s My /sha1 $cert.Thumbprint $package
    if ($LASTEXITCODE) { throw 'SignTool sign failed' }
    if ($VerifyOnHostedRunner) {
        # CurrentUser Root can display a native confirmation dialog. Use the elevated
        # disposable runner's machine store instead, for this freshly generated cert only.
        $trustPath = "Cert:\LocalMachine\Root\$($cert.Thumbprint)"
        if (Test-Path -LiteralPath $trustPath) { $trustPath = $null; throw 'Unexpected existing certificate' }
        Write-Host 'Importing temporary CI verification certificate'
        Import-Certificate -FilePath $cer -CertStoreLocation 'Cert:\LocalMachine\Root' -Confirm:$false | Out-Null
        if (!(Test-Path -LiteralPath $trustPath)) { throw 'Temporary trust import failed' }
        Write-Host 'Verifying APPX signature with SignTool'
        & $signtool verify /pa /v $package
        if ($LASTEXITCODE) { throw 'SignTool verify failed' }
        Write-Host 'APPX signature verified'
    } else {
        Write-Warning 'APPX signed; trust verification is not automatic on local machines. Verify on a trusted test device after reviewing the exported certificate.'
    }
    $vclibs = Join-Path ${env:ProgramFiles(x86)} 'Microsoft SDKs\Windows Kits\10\ExtensionSDKs\Microsoft.VCLibs\14.0\Appx\Retail\x64\Microsoft.VCLibs.x64.14.00.appx'
    if (Test-Path -LiteralPath $vclibs) {
        Copy-Item -LiteralPath $vclibs -Destination $outDir
    } else {
        Write-Warning 'VCLibs framework not found; a compatible x64 retail dependency may need to be provided separately.'
    }
    Get-ChildItem -LiteralPath $outDir -File | Get-FileHash -Algorithm SHA256 | Format-Table -AutoSize
} finally {
    if ($cert) {
        if ($trustPath -and (Test-Path -LiteralPath $trustPath)) {
            Remove-Item -LiteralPath $trustPath -Force -Confirm:$false -ErrorAction Stop
        }
        Remove-Item -LiteralPath ("Cert:\CurrentUser\My\" + $cert.Thumbprint) -DeleteKey -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
