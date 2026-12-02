#Requires -Version 7.3
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$ApoDll,

    [Parameter(Mandatory)]
    [string]$InnoCompiler
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).ProviderPath
$project = Join-Path $repo 'G321Studio.csproj'
$compiler = (Get-Item -LiteralPath $InnoCompiler).FullName
$version = ([xml](Get-Content -LiteralPath $project -Raw)).Project.PropertyGroup.Version
if ($version -notmatch '^\d+\.\d+\.\d+$') {
    throw 'G321Studio.csproj must specify a three-part release version.'
}

$payload = [IO.Directory]::CreateTempSubdirectory('g321-native-setup-')
try {
    $app = Join-Path $payload.FullName 'app'
    $effect = Join-Path $payload.FullName 'effect'
    $notices = Join-Path $payload.FullName 'notices'
    $compiled = Join-Path $payload.FullName 'output'
    $build = Join-Path $payload.FullName 'build'
    $null = New-Item -ItemType Directory -Path $app, $effect, $notices, $compiled
    $dll = Join-Path $effect 'G321AudioEffect.dll'
    Copy-Item -LiteralPath (Get-Item -LiteralPath $ApoDll).FullName -Destination $dll

    # Reject a non-DLL or the wrong architecture before compiling the installer.
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($dll))
    try {
        if ($reader.BaseStream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5A4D) {
            throw 'The APO payload is not a Windows PE binary.'
        }
        $reader.BaseStream.Position = 0x3C
        $header = $reader.ReadUInt32()
        if ($header -lt 64 -or $header -gt ($reader.BaseStream.Length - 24)) {
            throw 'The APO payload has an invalid PE header.'
        }
        $reader.BaseStream.Position = $header
        if ($reader.ReadUInt32() -ne 0x00004550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw 'The APO payload must target Windows x64.'
        }
        $reader.BaseStream.Position = $header + 22
        if (($reader.ReadUInt16() -band 0x2000) -eq 0) {
            throw 'The APO payload must be a DLL.'
        }
    } finally {
        $reader.Dispose()
    }

    $effectHash = (Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash
    dotnet publish $project -c Release -r win-x64 --self-contained true `
        -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
        -p:EnableCompressionInSingleFile=true -p:DebugType=None `
        "-p:InformationalVersion=$version-g321-apo" -p:IncludeSourceRevisionInInformationalVersion=false `
        --artifacts-path $build -o $app --nologo
    if ($LASTEXITCODE -ne 0) {
        throw "Publish for Windows x64 failed (exit $LASTEXITCODE)."
    }

    $assets = Join-Path $build 'obj/G321Studio/project.assets.json'
    $restore = Get-Content -Raw -LiteralPath $assets | ConvertFrom-Json -AsHashtable
    $runtimeDependencies = $restore.project.frameworks.Values.downloadDependencies
    $runtimeNotices = @(
        @{ Package = 'Microsoft.NETCore.App.Runtime.win-x64'; File = 'LICENSE.TXT'; Name = 'dotnet-LICENSE.txt' },
        @{ Package = 'Microsoft.NETCore.App.Runtime.win-x64'; File = 'THIRD-PARTY-NOTICES.TXT'; Name = 'dotnet-THIRD-PARTY-NOTICES.txt' },
        @{ Package = 'Microsoft.WindowsDesktop.App.Runtime.win-x64'; File = 'LICENSE'; Name = 'WindowsDesktop-LICENSE.txt' }
    )
    foreach ($notice in $runtimeNotices) {
        $runtime = $runtimeDependencies | Where-Object name -eq $notice.Package | Select-Object -First 1
        $runtimeVersion = ($runtime.version -split ',')[0].TrimStart('[')
        $relative = Join-Path $runtime.name.ToLowerInvariant() (Join-Path $runtimeVersion $notice.File)
        $source = $restore.packageFolders.Keys | ForEach-Object { Join-Path $_ $relative } |
            Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
        if (!$source) {
            throw "Could not find the notice for $($notice.Package) in the restored packages."
        }
        Copy-Item -LiteralPath $source -Destination (Join-Path $notices $notice.Name)
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'NAudio-LICENSE.txt') -Destination $notices
    Copy-Item -LiteralPath (Join-Path $repo 'LICENSE') -Destination (Join-Path $notices 'G321Studio-LICENSE.txt')

    $options = @(
        "/DPayloadRoot=$($payload.FullName)"
        "/DOutputFolder=$compiled"
        "/DEffectHash=$effectHash"
        "/DStudioVersion=$version"
    )
    & $compiler @options (Join-Path $PSScriptRoot 'G321StudioNative.iss')
    if ($LASTEXITCODE -ne 0) {
        throw "Inno Setup compilation failed (exit $LASTEXITCODE)."
    }

    $name = "G321-Studio-Setup-$version-Native-x64.exe"
    $setup = Join-Path $compiled $name
    $output = Join-Path $repo 'dist/native-apo'
    $null = New-Item -ItemType Directory -Path $output -Force
    $destination = Join-Path $output $name
    $incoming = Join-Path $output ('.g321-native-' + [Guid]::NewGuid().ToString('N') + '.tmp')
    try {
        [IO.File]::Copy($setup, $incoming)
        [IO.File]::Move($incoming, $destination, $true)
    } finally {
        [IO.File]::Delete($incoming)
    }

    Get-FileHash -LiteralPath $destination -Algorithm SHA256
} finally {
    $stagingPath = (Resolve-Path -LiteralPath $payload.FullName).ProviderPath
    $tempRoot = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).ProviderPath
    if ([IO.Path]::TrimEndingDirectorySeparator($tempRoot) -eq [IO.Path]::GetDirectoryName($stagingPath) -and
        [IO.Path]::GetFileName($stagingPath).StartsWith('g321-native-setup-', [StringComparison]::Ordinal)) {
        Remove-Item -LiteralPath $stagingPath -Recurse -Force
    }
}
