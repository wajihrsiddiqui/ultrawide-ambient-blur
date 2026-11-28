# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
    Build-time helper for compiling OBS Studio plugins against a binary OBS installation.

.DESCRIPTION
    The OBS Studio Windows installer ships no headers and no import libraries. This script
    inspects the installed obs.dll so that CMake can:

      -Mode Version  Print the DLL's ProductVersion (e.g. "version=32.2.2"), which selects the
                     matching obs-studio source tag for the libobs headers.

      -Mode Def      Parse the PE export directory and write a module-definition (.def) file
                     that lib.exe turns into obs.lib. Every export is classified by the
                     characteristics of the section it resolves into: exports that land in a
                     non-executable section are tagged DATA so the import library never emits
                     a call thunk for a variable. Forwarded exports are passed through.

    The OBS installation is only ever read. Output is written atomically (temp file + rename).
    Exit code 0 on success; on failure a diagnostic is written to stderr and the exit code is 1.

.NOTES
    Invoked by cmake/LocalOBSHelpers.cmake. Compatible with Windows PowerShell 5.1 and PowerShell 7.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][ValidateSet('Version', 'Def')][string] $Mode,
    [Parameter(Mandatory = $true)][string] $Dll,
    [string] $Out
)

Set-StrictMode -Version 3.0
$ErrorActionPreference = 'Stop'

trap {
    [Console]::Error.WriteLine("obs-pe-tool: $($_.Exception.Message)")
    exit 1
}

function Fail([string] $Message) {
    [Console]::Error.WriteLine("obs-pe-tool: $Message")
    exit 1
}

if (-not (Test-Path -LiteralPath $Dll -PathType Leaf)) { Fail "file not found: $Dll" }

# ---------------------------------------------------------------------------------------------
# Version
# ---------------------------------------------------------------------------------------------
if ($Mode -eq 'Version') {
    $info = (Get-Item -LiteralPath $Dll).VersionInfo
    $version = $info.ProductVersion
    if ([string]::IsNullOrWhiteSpace($version)) { $version = $info.FileVersion }
    if ([string]::IsNullOrWhiteSpace($version)) { Fail "no version resource in $Dll" }
    [Console]::Out.WriteLine('version=' + $version.Trim())
    exit 0
}

# ---------------------------------------------------------------------------------------------
# Export table -> .def
# ---------------------------------------------------------------------------------------------
if ([string]::IsNullOrWhiteSpace($Out)) { Fail '-Out is required with -Mode Def' }

$script:img = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Dll).ProviderPath)
$script:len = [long]$script:img.LongLength

function U16([long] $Offset) {
    if ($Offset -lt 0 -or $Offset + 2 -gt $script:len) { Fail ('truncated image: read at 0x{0:X}' -f $Offset) }
    return [long][BitConverter]::ToUInt16($script:img, [int]$Offset)
}

function U32([long] $Offset) {
    if ($Offset -lt 0 -or $Offset + 4 -gt $script:len) { Fail ('truncated image: read at 0x{0:X}' -f $Offset) }
    return [long][BitConverter]::ToUInt32($script:img, [int]$Offset)
}

function CString([long] $Offset) {
    if ($Offset -lt 0 -or $Offset -ge $script:len) { Fail ('string offset 0x{0:X} outside image' -f $Offset) }
    $end = [Array]::IndexOf($script:img, [byte]0, [int]$Offset)
    if ($end -lt 0) { Fail ('unterminated string at 0x{0:X}' -f $Offset) }
    return [System.Text.Encoding]::ASCII.GetString($script:img, [int]$Offset, [int]($end - $Offset))
}

# DOS + NT headers
if ((U16 0) -ne 0x5A4D) { Fail "$Dll is not a PE image (missing MZ signature)" }
$peOffset = U32 0x3C
if ((U32 $peOffset) -ne 0x00004550) { Fail "$Dll is not a PE image (missing PE signature)" }

$coff = $peOffset + 4
$machine = U16 $coff
$sectionCount = U16 ($coff + 2)
$optionalSize = U16 ($coff + 16)
$optional = $coff + 20

$magic = U16 $optional
if ($magic -ne 0x20B) { Fail ('unsupported optional header magic 0x{0:X}; expected a 64-bit (PE32+) image' -f $magic) }

# PE32+: NumberOfRvaAndSizes at +108, DataDirectory[0] (exports) at +112
if ((U32 ($optional + 108)) -lt 1) { Fail "$Dll has no data directories" }
$exportRva = U32 ($optional + 112)
$exportSize = U32 ($optional + 116)
if ($exportRva -eq 0 -or $exportSize -eq 0) { Fail "$Dll has no export directory" }

# Section table
$sectionTable = $optional + $optionalSize
$sections = New-Object System.Collections.Generic.List[object]
for ($i = 0; $i -lt $sectionCount; $i++) {
    $s = $sectionTable + 40 * $i
    $virtualSize = U32 ($s + 8)
    $rawSize = U32 ($s + 16)
    $sections.Add([pscustomobject]@{
            VirtualAddress = U32 ($s + 12)
            Extent         = [Math]::Max($virtualSize, $rawSize)
            RawPointer     = U32 ($s + 20)
            RawSize        = $rawSize
            Flags          = U32 ($s + 36)
        })
}

function Find-Section([long] $Rva) {
    foreach ($section in $sections) {
        if ($Rva -ge $section.VirtualAddress -and $Rva -lt $section.VirtualAddress + $section.Extent) { return $section }
    }
    return $null
}

function RvaToOffset([long] $Rva) {
    $section = Find-Section $Rva
    if ($null -eq $section) { Fail ('RVA 0x{0:X} is outside every section' -f $Rva) }
    $delta = $Rva - $section.VirtualAddress
    if ($delta -ge $section.RawSize) { Fail ('RVA 0x{0:X} has no file backing' -f $Rva) }
    return $section.RawPointer + $delta
}

# IMAGE_EXPORT_DIRECTORY
$exportDir = RvaToOffset $exportRva
$imageName = CString (RvaToOffset (U32 ($exportDir + 12)))
$functionCount = U32 ($exportDir + 20)
$nameCount = U32 ($exportDir + 24)
$functionTable = RvaToOffset (U32 ($exportDir + 28))
$nameTable = RvaToOffset (U32 ($exportDir + 32))
$ordinalTable = RvaToOffset (U32 ($exportDir + 36))
if ($nameCount -eq 0) { Fail "$Dll exports no symbols by name" }

$IMAGE_SCN_MEM_EXECUTE = 0x20000000
$entries = New-Object System.Collections.Generic.List[string]
$seen = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::Ordinal)
$dataCount = 0
$forwardCount = 0
$skipCount = 0

for ($i = 0; $i -lt $nameCount; $i++) {
    $name = CString (RvaToOffset (U32 ($nameTable + 4 * $i)))
    $index = U16 ($ordinalTable + 2 * $i)
    if ($index -ge $functionCount) { Fail "export '$name' has out-of-range ordinal index $index" }

    # Only plain C identifiers can be referenced from plugin code; anything else would need
    # quoting in the .def and is not part of the libobs C API.
    if ($name -cnotmatch '^[A-Za-z_][A-Za-z0-9_]*$') {
        $skipCount++
        [Console]::Error.WriteLine("obs-pe-tool: warning: skipping non-identifier export '$name'")
        continue
    }
    if (-not $seen.Add($name)) { Fail "duplicate export name '$name'" }

    $targetRva = U32 ($functionTable + 4 * $index)
    if ($targetRva -ge $exportRva -and $targetRva -lt $exportRva + $exportSize) {
        $forwardCount++
        $entries.Add("    $name")
        continue
    }

    $section = Find-Section $targetRva
    if ($null -eq $section) { Fail "export '$name' resolves outside every section" }
    if (($section.Flags -band $IMAGE_SCN_MEM_EXECUTE) -eq 0) {
        $dataCount++
        $entries.Add("    $name DATA")
    }
    else {
        $entries.Add("    $name")
    }
}

$machineName = switch ($machine) {
    0x8664 { 'x64' }
    0xAA64 { 'ARM64' }
    0x014C { 'x86' }
    default { 'unknown' }
}

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('; Generated by cmake/obs-pe-tool.ps1 - do not edit.')
$lines.Add("; Source image: $Dll")
$lines.Add("LIBRARY `"$imageName`"")
$lines.Add('EXPORTS')
$lines.AddRange($entries)

$outPath = [System.IO.Path]::GetFullPath($Out)
$outDir = [System.IO.Path]::GetDirectoryName($outPath)
if (-not [System.IO.Directory]::Exists($outDir)) { [void][System.IO.Directory]::CreateDirectory($outDir) }
$tempPath = "$outPath.tmp"
[System.IO.File]::WriteAllLines($tempPath, $lines.ToArray(), (New-Object System.Text.ASCIIEncoding))
if ([System.IO.File]::Exists($outPath)) { [System.IO.File]::Delete($outPath) }
[System.IO.File]::Move($tempPath, $outPath)

[Console]::Out.WriteLine("machine=$machineName")
[Console]::Out.WriteLine("image=$imageName")
[Console]::Out.WriteLine("exports=$($entries.Count)")
[Console]::Out.WriteLine("data_exports=$dataCount")
[Console]::Out.WriteLine("forwarded_exports=$forwardCount")
[Console]::Out.WriteLine("skipped_exports=$skipCount")
exit 0
