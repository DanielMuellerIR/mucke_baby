#ifndef BuildVersion
#error BuildVersion is required.
#endif
#ifndef RuntimeDir
#error RuntimeDir is required.
#endif
#ifndef LauncherExe
#error LauncherExe is required.
#endif
#ifndef OutputDir
#error OutputDir is required.
#endif
#ifndef InstallName
#define InstallName "MuckeBaby"
#endif
#ifndef DisplayName
#define DisplayName "Mucke, Baby!"
#endif

[Setup]
AppId={#InstallName}.Windows
AppName={#DisplayName}
AppVersion={#BuildVersion}
VersionInfoVersion={#BuildVersion}
DefaultDirName={localappdata}\Programs\{#InstallName}
DisableDirPage=yes
DefaultGroupName={#DisplayName}
DisableProgramGroupPage=yes
OutputDir={#OutputDir}
OutputBaseFilename={#InstallName}-{#BuildVersion}-windows-x64
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
SetupMutex={#InstallName}.Windows.Setup
CloseApplications=no
RestartApplications=no
UninstallDisplayIcon={app}\MuckeBabyLauncher.exe
Compression=lzma2
WizardStyle=modern

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"

[CustomMessages]
english.ExistingVersion=This version already has an application folder. Install a newer version or uninstall this installation first.
german.ExistingVersion=Für diese Version gibt es bereits einen Programmordner. Installiere eine neuere Version oder entferne zuerst diese Installation.
english.StageFailed=The new version could not be prepared for the next start.
german.StageFailed=Die neue Version konnte nicht für den nächsten Start vorbereitet werden.
english.CloseBeforeUninstall=Quit Mucke, Baby! before uninstalling.
german.CloseBeforeUninstall=Beende Mucke, Baby! vor der Deinstallation.

[Files]
Source: "{#LauncherExe}"; DestDir: "{app}"; DestName: "MuckeBabyLauncher.exe"; Flags: onlyifdoesntexist
Source: "{#RuntimeDir}\*"; DestDir: "{app}\versions\{#BuildVersion}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#DisplayName}"; Filename: "{app}\MuckeBabyLauncher.exe"; WorkingDir: "{app}"

[UninstallDelete]
Type: files; Name: "{app}\mucke-install.state"
Type: files; Name: "{app}\mucke-install.state.new"
Type: files; Name: "{app}\mucke-install.lock"
Type: files; Name: "{app}\mucke-launch.lock"
Type: dirifempty; Name: "{app}\versions"
Type: dirifempty; Name: "{app}"

[Code]
var
  StageFailed: Boolean;
  UninstallLease: THandle;

function OpenLaunchLease(FileName: String; DesiredAccess, ShareMode: LongWord;
  SecurityAttributes: THandle; CreationDisposition, Flags: LongWord;
  TemplateFile: THandle): THandle;
  external 'CreateFileW@kernel32.dll stdcall uninstallonly';
function CloseLaunchLease(Handle: THandle): LongInt;
  external 'CloseHandle@kernel32.dll stdcall uninstallonly';

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  { Dieselbe Binärversion kann gesperrt, vorbereitet oder aktiv sein. }
  if DirExists(ExpandConstant('{app}\versions\{#BuildVersion}')) then
    Result := CustomMessage('ExistingVersion');
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
begin
  if CurStep <> ssPostInstall then
    Exit;
  StageFailed := not Exec(ExpandConstant('{app}\MuckeBabyLauncher.exe'),
    '--stage {#BuildVersion}', ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  if not StageFailed then
    StageFailed := ResultCode <> 0;
  if StageFailed then
    SuppressibleMsgBox(CustomMessage('StageFailed'), mbError, MB_OK, IDOK);
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
  if StageFailed then
    Result := 23;
end;

function InitializeUninstall: Boolean;
begin
  { Die Deinstallation löscht nur protokollierte Paketdateien und diese Zustandsdaten.
    Die Sperre gilt bis zum Ende. FILE_SHARE_DELETE gestattet das Entfernen der Sperrdatei. }
  UninstallLease := OpenLaunchLease(ExpandConstant('{app}\mucke-launch.lock'),
    $C0000000, $00000004, 0, 4, $00200000, 0);
  { CreateFileW meldet einen Fehler mit einheitlich gesetzten unteren 32 Handle-Bits. }
  Result := LongWord(UninstallLease) <> $FFFFFFFF;
  if not Result then
    SuppressibleMsgBox(CustomMessage('CloseBeforeUninstall'), mbError, MB_OK, IDOK);
end;

procedure DeinitializeUninstall;
begin
  if (UninstallLease <> 0) and (LongWord(UninstallLease) <> $FFFFFFFF) then
    CloseLaunchLease(UninstallLease);
end;
