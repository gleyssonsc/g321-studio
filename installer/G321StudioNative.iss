#ifndef PayloadRoot
  #error Specify PayloadRoot.
#endif
#ifndef OutputFolder
  #error Specify OutputFolder.
#endif
#ifndef EffectHash
  #error Specify the expected SHA-256 of the audio effect.
#endif
#ifndef StudioVersion
  #error Specify the version.
#endif
#if Ver < 0x06070300
  #error Inno Setup 6.7.3 or later is required.
#endif

#define StudioExe "G321 Studio.exe"
#define EffectDll "G321AudioEffect.dll"
#define EffectScript "Set-StudioAudioEffect.ps1"

[Setup]
AppId={{653ED62E-C65F-4D37-BBF7-8B55A029516D}
AppName=G321 Studio
AppVersion={#StudioVersion}
DefaultDirName={autopf}\G321 Studio
DisableDirPage=yes
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#StudioExe}
SetupIconFile=..\Assets\G321.ico
VersionInfoDescription=G321 Studio
OutputDir={#OutputFolder}
OutputBaseFilename=G321-Studio-Setup-{#StudioVersion}-Native-x64
ShowLanguageDialog=yes
SetupLogging=yes
UninstallLogging=yes
Compression=lzma2
SolidCompression=no
MinVersion=10.0.19041
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
PrivilegesRequired=admin
AppMutex=Local\G321 Studio
CloseApplications=no
RestartApplications=no

[Languages]
Name: "ptbr"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[LangOptions]
ptbr.LanguageName=Português (Brasil)

[CustomMessages]
ptbr.AppLanguage=pt-BR
en.AppLanguage=en-US
ptbr.StartupTask=Iniciar o G321 Studio na bandeja ao entrar no Windows
en.StartupTask=Start G321 Studio in the notification area when signing in to Windows
ptbr.LaunchStudio=Iniciar o G321 Studio na bandeja
en.LaunchStudio=Start G321 Studio in the notification area
ptbr.ConnectReceiver=Conecte o receptor USB do G321 LIGHTSPEED antes de instalar. O áudio do Windows será reiniciado durante a configuração.
en.ConnectReceiver=Connect the G321 LIGHTSPEED USB receiver before installing. Windows audio will restart during setup.
ptbr.PreviousInstall=Desinstale a versão anterior do G321 Studio antes de instalar esta compilação.
en.PreviousInstall=Uninstall the previous version of G321 Studio before installing this build.
ptbr.EffectSetupFailed=Não foi possível configurar o efeito de áudio. Conecte o receptor G321 LIGHTSPEED e confira o log da instalação.
en.EffectSetupFailed=The audio effect could not be configured. Connect the G321 LIGHTSPEED receiver and check the setup log.
ptbr.EffectRemovalFailed=Não foi possível restaurar os aprimoramentos anteriores do G321. Confira o log da desinstalação.
en.EffectRemovalFailed=The previous G321 audio enhancements could not be restored. Check the uninstall log.
ptbr.ProtectedTempRequired=A instalação precisa de uma pasta temporária em um disco local com controle de acesso.
en.ProtectedTempRequired=Setup needs a temporary folder on a local volume with access controls.

[Tasks]
Name: "startup"; Description: "{cm:StartupTask}"

[Files]
Source: "{#PayloadRoot}\effect\{#EffectDll}"; Flags: dontcopy
Source: "..\apo\{#EffectScript}"; DestDir: "{commonpf64}\G321 Studio Audio Effect"; Flags: ignoreversion
Source: "{#PayloadRoot}\app\{#StudioExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PayloadRoot}\notices\*"; DestDir: "{app}\Licenças"; Flags: ignoreversion

[Registry]
Root: HKLM; Subkey: "Software\G321 Studio"; ValueType: string; ValueName: "Language"; ValueData: "{cm:AppLanguage}"; Flags: uninsdeletevalue uninsdeletekeyifempty

[Icons]
Name: "{commonprograms}\G321 Studio"; Filename: "{app}\{#StudioExe}"; WorkingDir: "{app}"
Name: "{commonstartup}\G321 Studio"; Filename: "{app}\{#StudioExe}"; WorkingDir: "{app}"; Tasks: startup

[Run]
Filename: "{app}\{#StudioExe}"; Description: "{cm:LaunchStudio}"; WorkingDir: "{app}"; Flags: postinstall nowait skipifsilent runasoriginaluser

[Code]
const
  UninstallKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{653ED62E-C65F-4D37-BBF7-8B55A029516D}_is1';
  EffectKey = 'SOFTWARE\G321Studio\AudioEffect';
  DriveFixed = 3;
  FilePersistentAcls = $00000008;

var
  RegisteredEffect: Boolean;
  InstalledStudio: Boolean;

function GetDriveType(const RootPath: String): Cardinal;
  external 'GetDriveTypeW@kernel32.dll stdcall';
function GetVolumePathName(const Path, VolumePath: String; BufferLength: Cardinal): Boolean;
  external 'GetVolumePathNameW@kernel32.dll stdcall';
function GetVolumeInformation(const RootPath: String; VolumeName, VolumeNameSize,
  SerialNumber, MaximumComponentLength: Cardinal; var FileSystemFlags: Cardinal;
  FileSystemName, FileSystemNameSize: Cardinal): Boolean;
  external 'GetVolumeInformationW@kernel32.dll stdcall';

function HasProtectedTempVolume(const TempPath: String): Boolean;
var
  DriveRoot, VolumeRoot: String;
  FileSystemFlags: Cardinal;
begin
  Result := False;
  DriveRoot := AddBackslash(ExtractFileDrive(TempPath));
  SetLength(VolumeRoot, Length(TempPath) + 2);
  if not GetVolumePathName(TempPath, VolumeRoot, Length(VolumeRoot)) then
    Exit;
  SetLength(VolumeRoot, Pos(#0, VolumeRoot) - 1);
  if CompareText(VolumeRoot, DriveRoot) <> 0 then
    Exit;
  Result := (GetDriveType(DriveRoot) = DriveFixed) and
    GetVolumeInformation(DriveRoot, 0, 0, 0, 0, FileSystemFlags, 0, 0) and
    ((FileSystemFlags and FilePersistentAcls) <> 0);
end;

procedure InitializeWizard;
begin
  WizardForm.WelcomeLabel2.Caption := WizardForm.WelcomeLabel2.Caption + #13#10#13#10 +
    CustomMessage('ConnectReceiver');
end;

function RunEffectSetup(const ScriptPath, Parameters: String): Boolean;
var
  ExitCode, I: Integer;
  Output: TExecOutput;
begin
  Result := False;
  if ExecAndCaptureOutput(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      '-NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File ' + AddQuotes(ScriptPath) +
      ' ' + Parameters, ExpandConstant('{sys}'), SW_SHOWNORMAL, ewWaitUntilTerminated, ExitCode, Output) then
  begin
    for I := 0 to GetArrayLength(Output.StdErr) - 1 do
      Log(Output.StdErr[I]);
    Log(Format('G321 audio effect setup exit code: %d', [ExitCode]));
    Result := ExitCode = 0;
  end
  else
    Log(Format('Could not start audio effect setup: %d', [ExitCode]));
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if RegKeyExists(HKCU, UninstallKey) or RegKeyExists(HKLM, UninstallKey) or RegKeyExists(HKLM, EffectKey) then
  begin
    Result := CustomMessage('PreviousInstall');
    Exit;
  end;

  if not HasProtectedTempVolume(ExpandConstant('{tmp}')) then
  begin
    Result := CustomMessage('ProtectedTempRequired');
    Exit;
  end;

  try
    ExtractTemporaryFile('{#EffectDll}');
    ExtractTemporaryFile('{#EffectScript}');
    RegisteredEffect := RunEffectSetup(ExpandConstant('{tmp}\{#EffectScript}'),
      '-Auto -DllPath ' + AddQuotes(ExpandConstant('{tmp}\{#EffectDll}')) + ' -Sha256 {#EffectHash}');
  except
    Log(GetExceptionMessage);
  end;
  if not RegisteredEffect then
    Result := CustomMessage('EffectSetupFailed');
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    InstalledStudio := True;
end;

procedure DeinitializeSetup;
begin
  if RegisteredEffect and not InstalledStudio then
    if not RunEffectSetup(ExpandConstant('{tmp}\{#EffectScript}'), '-Restore') then
      Log(CustomMessage('EffectRemovalFailed'));
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if (CurUninstallStep = usUninstall) and RegKeyExists(HKLM, EffectKey) then
    if not RunEffectSetup(ExpandConstant('{commonpf64}\G321 Studio Audio Effect\{#EffectScript}'), '-Restore') then
      RaiseException(CustomMessage('EffectRemovalFailed'));
end;
