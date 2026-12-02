# Local evaluation on an existing G321 LIGHTSPEED endpoint.
[CmdletBinding(DefaultParameterSetName = 'Install')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Auto')]
    [switch]$Auto,

    [Parameter(Mandatory, ParameterSetName = 'Install')]
    [Parameter(Mandatory, ParameterSetName = 'Auto')]
    [string]$DllPath,

    [Parameter(Mandatory, ParameterSetName = 'Install')]
    [Parameter(Mandatory, ParameterSetName = 'Auto')]
    [ValidatePattern('^[0-9a-fA-F]{64}$')]
    [string]$Sha256,

    [Parameter(Mandatory, ParameterSetName = 'Install')]
    [guid]$Endpoint,

    [Parameter(Mandatory, ParameterSetName = 'Install')]
    [ValidatePattern('^S-1-5-21(?:-[0-9]+){4}$')]
    [string]$UserSid,

    [Parameter(Mandatory, ParameterSetName = 'Restore')]
    [switch]$Restore
)

$ErrorActionPreference = 'Stop'
$env:PSModulePath = Join-Path $PSHOME 'Modules'
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
if (![Security.Principal.WindowsPrincipal]::new($identity).IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'This operation requires administrator privileges.'
}
if (![Environment]::Is64BitProcess -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') {
    throw 'This local evaluation script is for Windows x64.'
}

$programFiles = [Environment]::GetFolderPath('ProgramFiles')
$installDir = Join-Path $programFiles 'G321 Studio Audio Effect'
$installedDll = Join-Path $installDir 'G321AudioEffect.dll'
$root = 'HKLM:\SOFTWARE\G321Studio\AudioEffect'
$classes = 'HKLM:\SOFTWARE\Classes'
$clsid = '{2DF9E5CF-61B4-4D00-AD08-CF534B071603}'
$clsidPath = Join-Path $classes "CLSID\$clsid"
$registrationPath = Join-Path $classes "AudioEngine\AudioProcessingObjects\$clsid"
$fxPrefix = '{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}'
$sfxName = "$fxPrefix,5"
$efxName = "$fxPrefix,7"
$disableEffectsName = '{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5'
$efxModesName = '{d3993a3f-99c2-4402-b5ec-a92a0367664b},7'
$defaultMode = '{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}'
$equalizerApoSfx = '{EACD2258-FCAC-4FF4-B36D-419E924A6D79}'
$equalizerApoEfx = '{EC1CC9CE-FAED-4822-828A-82A81A6F018F}'

function Get-EffectsPath([guid]$Id) {
    "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\Render\$($Id.ToString('B'))\FxProperties"
}

function Write-EffectValue([string]$Path, [string]$Name, $Value,
    [Microsoft.Win32.RegistryValueKind]$Kind = 'String') {
    $keyPath = $Path.Substring('HKLM:\'.Length)
    $rights = [Security.AccessControl.RegistryRights]::QueryValues -bor
        [Security.AccessControl.RegistryRights]::SetValue
    $key = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($keyPath,
        [Microsoft.Win32.RegistryKeyPermissionCheck]::ReadWriteSubTree, $rights)
    if (!$key) { throw 'Could not open the render endpoint effects key.' }
    try {
        if ($null -ne $Value -and $Value -ne '') {
            $key.SetValue($Name, $Value, $Kind)
        } else {
            $key.DeleteValue($Name, $false)
        }
    } finally {
        $key.Dispose()
    }
}

function Restore-Endpoint([string]$Path, [string]$PreviousSfx, [string]$PreviousEfx,
    [bool]$RemovedSfx, [int]$PreviousDisabled, [bool]$AddedEfxModes) {
    $effects = Get-Item -LiteralPath $Path
    $current = $effects.GetValue($efxName)
    if ($current -eq $clsid) {
        if ($PreviousEfx -eq $equalizerApoEfx -and
            !(Test-Path -LiteralPath (Join-Path $classes "CLSID\$equalizerApoEfx\InprocServer32"))) {
            $PreviousEfx = ''
        }
        Write-EffectValue $Path $efxName $PreviousEfx
    }
    if ($RemovedSfx -and !$effects.GetValue($sfxName) -and
        (Test-Path -LiteralPath (Join-Path $classes "CLSID\$PreviousSfx\InprocServer32"))) {
        Write-EffectValue $Path $sfxName $PreviousSfx
    }
    $modes = $effects.GetValue($efxModesName)
    if ($AddedEfxModes -and $null -ne $modes -and @($modes).Count -eq 1 -and $modes[0] -eq $defaultMode) {
        Write-EffectValue $Path $efxModesName $null
    }
    if ($PreviousDisabled -ne 0 -and $null -eq $effects.GetValue($disableEffectsName)) {
        Write-EffectValue $Path $disableEffectsName $PreviousDisabled 'DWord'
    }
}

if ($Restore) {
    if (!(Test-Path -LiteralPath $root)) { return }
    $backup = Get-ItemProperty -LiteralPath $root
    $fx = Get-EffectsPath $backup.Endpoint
    if (Test-Path -LiteralPath $fx) {
        $current = (Get-Item -LiteralPath $fx).GetValue($efxName)
        if ($current -eq $clsid -or ($backup.Restoring -and
            (!$current -or $current -eq $backup.PreviousEfx))) {
            Set-ItemProperty -LiteralPath $root -Name Restoring -Value 1 -Type DWord
            Restore-Endpoint $fx $backup.PreviousSfx $backup.PreviousEfx ([bool]$backup.RemovedSfx) `
                ([int]$backup.PreviousDisabled) ([bool]$backup.AddedEfxModes)
        }
    }
    Restart-Service -Name Audiosrv -Force
    foreach ($path in $registrationPath, $clsidPath) {
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse }
    }
    [IO.File]::Delete($installedDll)
    Remove-Item -LiteralPath $root -Recurse
    [IO.File]::Delete((Join-Path $installDir 'Set-StudioAudioEffect.ps1'))
    if ((Test-Path -LiteralPath $installDir) -and
        !(Get-ChildItem -LiteralPath $installDir -Force | Select-Object -First 1)) {
        Remove-Item -LiteralPath $installDir
    }
    return
}

if ($Auto) {
    $candidates = @(Get-PnpDevice -PresentOnly -Class AudioEndpoint | Where-Object {
        $_.InstanceId -match '^SWD\\MMDEVAPI\\\{0\.0\.0\.00000000\}\.\{[\da-f-]+\}$' -and
        (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_Parent' -ErrorAction SilentlyContinue).Data -match
        '^USB\\VID_046D&PID_0B39&MI_00\\'
    })
    if ($candidates.Count -ne 1) {
        throw 'Connect exactly one G321 LIGHTSPEED receiver before installing.'
    }
    $Endpoint = [guid]($candidates[0].InstanceId.Split('.')[-1])

    # With alternate administrator credentials, the shell still belongs to the signed-in user.
    $session = (Get-Process -Id $PID).SessionId
    $shell = Get-CimInstance Win32_Process -Filter "Name = 'explorer.exe' AND SessionId = $session" |
        Where-Object ExecutablePath -EQ (Join-Path $env:windir 'explorer.exe') | Select-Object -First 1
    if ($shell) {
        $owner = Invoke-CimMethod -InputObject $shell -MethodName GetOwnerSid
        if ($owner.ReturnValue -ne 0 -or !$owner.Sid) { throw 'Could not identify the signed-in user.' }
        $UserSid = $owner.Sid
    } else {
        $UserSid = $identity.User.Value
    }
    $previousStudio = "Registry::HKEY_USERS\$UserSid\Software\Microsoft\Windows\CurrentVersion\Uninstall\{653ED62E-C65F-4D37-BBF7-8B55A029516D}_is1"
    if (Test-Path -LiteralPath $previousStudio) {
        throw 'Uninstall the previous per-user G321 Studio before installing this build.'
    }
}

$device = "SWD\MMDEVAPI\{0.0.0.00000000}.$($Endpoint.ToString('B'))"
$parent = (Get-PnpDeviceProperty -InstanceId $device -KeyName 'DEVPKEY_Device_Parent').Data
if ($parent -notmatch '^USB\\VID_046D&PID_0B39&MI_00\\') {
    throw 'The selected endpoint is not a G321 LIGHTSPEED USB receiver render device.'
}

$fx = Get-EffectsPath $Endpoint
$properties = Get-Item -LiteralPath $fx
$previousSfx = $properties.GetValue($sfxName)
$previousEfx = $properties.GetValue($efxName)
$previousDisabled = $properties.GetValue($disableEffectsName)
if ($null -ne $previousDisabled -and $properties.GetValueKind($disableEffectsName) -ne 'DWord') {
    throw 'The render endpoint has an invalid audio enhancements setting.'
}
$addEfxModes = $null -eq $properties.GetValue($efxModesName)
if ($previousEfx -and $previousEfx -ne $equalizerApoEfx) {
    throw 'The render endpoint already has a different endpoint effect registered.'
}
foreach ($property in 1, 2, 6, 13, 14, 15) {
    if (@($properties.GetValue("$fxPrefix,$property")) -contains $equalizerApoSfx -or
        @($properties.GetValue("$fxPrefix,$property")) -contains $equalizerApoEfx) {
        throw 'This Equalizer APO registration uses a different effect layout.'
    }
}
foreach ($path in $root, $clsidPath, $registrationPath, $installDir) {
    if (Test-Path -LiteralPath $path) { throw "Already exists: $path. Restore the existing installation first." }
}

$payload = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $DllPath).Path)
$sha = [Security.Cryptography.SHA256]::Create()
try { $actual = [BitConverter]::ToString($sha.ComputeHash($payload)).Replace('-', '') }
finally { $sha.Dispose() }
if ($actual -ine $Sha256) { throw 'The APO payload failed SHA-256 verification.' }

$removeSfx = $previousSfx -eq $equalizerApoSfx
try {
    New-Item -ItemType Directory -Path $installDir | Out-Null
    [IO.File]::WriteAllBytes($installedDll, $payload)

    New-Item -Path "$clsidPath\InprocServer32" -Force | Out-Null
    Set-Item -LiteralPath "$clsidPath\InprocServer32" -Value $installedDll
    Set-ItemProperty -LiteralPath "$clsidPath\InprocServer32" -Name ThreadingModel -Value Both

    New-Item -Path $registrationPath -Force | Out-Null
    $apoProperties = @{
        FriendlyName = 'G321 Studio Equalizer'
        Copyright = 'G321 Studio contributors'
        APOInterface0 = '{FD7F2B29-24D0-4B5C-B177-592C39F9CA10}'
    }
    foreach ($entry in $apoProperties.GetEnumerator()) {
        Set-ItemProperty -LiteralPath $registrationPath -Name $entry.Key -Value $entry.Value -Type String
    }
    $apoNumbers = @{
        MajorVersion = 1; MinorVersion = 0; Flags = 15
        MinInputConnections = 1; MaxInputConnections = 1
        MinOutputConnections = 1; MaxOutputConnections = 1
        MaxInstances = -1; NumAPOInterfaces = 1
    }
    foreach ($entry in $apoNumbers.GetEnumerator()) {
        Set-ItemProperty -LiteralPath $registrationPath -Name $entry.Key -Value $entry.Value -Type DWord
    }

    $settings = "$root\Settings"
    New-Item -Path $settings -Force | Out-Null
    $writer = [Security.Principal.SecurityIdentifier]::new($UserSid)
    Set-ItemProperty -LiteralPath $root -Name Endpoint -Value $Endpoint.ToString('B') -Type String
    Set-ItemProperty -LiteralPath $root -Name VoiceOwnerSid -Value $writer.Value -Type String
    Set-ItemProperty -LiteralPath $root -Name VoiceMapId -Value ([guid]::NewGuid().ToString('D')) -Type String
    Set-ItemProperty -LiteralPath $root -Name PreviousSfx -Value ([string]$previousSfx) -Type String
    Set-ItemProperty -LiteralPath $root -Name PreviousEfx -Value ([string]$previousEfx) -Type String
    Set-ItemProperty -LiteralPath $root -Name RemovedSfx -Value ([int]$removeSfx) -Type DWord
    Set-ItemProperty -LiteralPath $root -Name PreviousDisabled -Value ([int]$previousDisabled) -Type DWord
    Set-ItemProperty -LiteralPath $root -Name AddedEfxModes -Value ([int]$addEfxModes) -Type DWord
    $settingsProviderPath = (Get-Item -LiteralPath $settings).PSPath
    $acl = Get-Acl -Path $settingsProviderPath
    $reader = [Security.Principal.SecurityIdentifier]::new('S-1-5-19')
    $acl.AddAccessRule([Security.AccessControl.RegistryAccessRule]::new($writer, 'QueryValues, SetValue', 'Allow'))
    $acl.AddAccessRule([Security.AccessControl.RegistryAccessRule]::new($reader, 'ReadKey', 'Allow'))
    Set-Acl -Path $settingsProviderPath -AclObject $acl
    if ($removeSfx) { Write-EffectValue $fx $sfxName '' }
    if ($previousDisabled) { Write-EffectValue $fx $disableEffectsName $null }
    if ($addEfxModes) { Write-EffectValue $fx $efxModesName ([string[]]@($defaultMode)) 'MultiString' }
    Write-EffectValue $fx $efxName $clsid
    Restart-Service -Name Audiosrv -Force
}
catch {
    Restore-Endpoint $fx $previousSfx $previousEfx $removeSfx ([int]$previousDisabled) $addEfxModes
    foreach ($path in $registrationPath, $clsidPath, $root) {
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse }
    }
    if (Test-Path -LiteralPath $installedDll) { Remove-Item -LiteralPath $installedDll }
    if (Test-Path -LiteralPath $installDir) { Remove-Item -LiteralPath $installDir }
    throw
}
