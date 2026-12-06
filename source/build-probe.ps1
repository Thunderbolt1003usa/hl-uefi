[CmdletBinding()]
param(
    [string] $Edk2 = (Join-Path $PSScriptRoot '../edk2'),
    [string] $BuildDir = (Join-Path $PSScriptRoot 'build'),
    [string] $EdkLibC = (Join-Path $PSScriptRoot '../edk2-libc')
)

$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$visualStudio) { throw 'Visual Studio Build Tools with the x64 C++ toolchain is required.' }
$toolsRoot = Join-Path $visualStudio 'VC/Tools/MSVC'
$toolset = Get-ChildItem -LiteralPath $toolsRoot -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
$compiler = Join-Path $toolset.FullName 'bin/Hostx64/x64/cl.exe'
$linker = Join-Path $toolset.FullName 'bin/Hostx64/x64/link.exe'
$toolsetInclude = Join-Path $toolset.FullName 'include'
$edkInclude = Join-Path (Resolve-Path -LiteralPath $Edk2) 'MdePkg/Include'
$libcInclude = Join-Path (Resolve-Path -LiteralPath $EdkLibC) 'StdLib/Include'
New-Item -ItemType Directory -Path $BuildDir -Force | Out-Null
$buildPath = (Resolve-Path -LiteralPath $BuildDir).Path
$objects = @()

foreach ($source in 'firmware.c', 'native/hid_report.c', 'probe.c') {
    $object = Join-Path $buildPath ([IO.Path]::GetFileNameWithoutExtension($source) + '.obj')
    & $compiler /nologo /std:c17 /c /O2 /Oi /GS- /Gs32768 /Zl /W4 /WX /X `
        /FIUefi.h "/I$edkInclude" "/I$edkInclude/X64" "/I$libcInclude" "/I$libcInclude/X64" `
        "/I$toolsetInclude" "/Fo$object" (Join-Path $PSScriptRoot $source)
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $source ($LASTEXITCODE)." }
    $objects += $object
}

$probe = Join-Path $buildPath 'probe.efi'
& $linker /nologo /machine:x64 /subsystem:efi_application /entry:EfiMain /nodefaultlib /fixed:no `
    /incremental:no /out:$probe @objects
if ($LASTEXITCODE -ne 0) { throw "Link failed ($LASTEXITCODE)." }
Get-Item -LiteralPath $probe
