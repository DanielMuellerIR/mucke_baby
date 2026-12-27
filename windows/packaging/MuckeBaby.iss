#ifndef BuildVersion
#error BuildVersion is required.
#endif
#ifndef RuntimeDir
#error RuntimeDir is required.
#endif
#ifndef LauncherExe
#error LauncherExe is required.
#endif
#ifndef InventoryFile
#error InventoryFile is required.
#endif
#ifndef InventoryHash
#error InventoryHash is required.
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
Name: "english"; MessagesFile: "compiler:Default.isl"; LicenseFile: "VC-Runtime-en.txt"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"; LicenseFile: "VC-Runtime-de.txt"

[CustomMessages]
english.ExistingVersion=This version already runs, is prepared, or is older than the installed version.
german.ExistingVersion=Diese Version läuft bereits, ist vorbereitet oder älter als die installierte Version.
english.VersionDirectoryFailed=Setup could not create a new folder for this version.
german.VersionDirectoryFailed=Setup konnte keinen neuen Ordner für diese Version anlegen.
english.StageFailed=The new version could not be prepared for the next start.
german.StageFailed=Die neue Version konnte nicht für den nächsten Start vorbereitet werden.
english.CloseBeforeUninstall=Quit Mucke, Baby! before uninstalling.
german.CloseBeforeUninstall=Beende Mucke, Baby! vor der Deinstallation.

[Dirs]
Name: "{code:PackageDirectory}"; Flags: uninsalwaysuninstall

[Files]
Source: "{#LauncherExe}"; DestName: "MuckeStageCheck.exe"; Flags: dontcopy noencryption
Source: "{#LauncherExe}"; DestDir: "{app}"; DestName: "MuckeBabyLauncher.exe"; Flags: onlyifdoesntexist
Source: "{#LauncherExe}"; DestDir: "{code:PackageDirectory}"; DestName: "MuckeLauncherUpdate.exe"; Flags: ignoreversion
Source: "{#RuntimeDir}\*"; DestDir: "{code:PackageDirectory}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#InventoryFile}"; DestDir: "{app}\versions"; DestName: "{code:InventoryName}"; Flags: onlyifdoesntexist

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
  PackageFolder: String;
  UninstallLease: THandle;

function OpenLaunchLease(FileName: String; DesiredAccess, ShareMode: LongWord;
  SecurityAttributes: THandle; CreationDisposition, Flags: LongWord;
  TemplateFile: THandle): THandle;
  external 'CreateFileW@kernel32.dll stdcall uninstallonly';
function CloseLaunchLease(Handle: THandle): LongInt;
  external 'CloseHandle@kernel32.dll stdcall uninstallonly';

function ReplaceLauncher(Source, Destination: String; Flags: LongWord): LongInt;
  external 'MoveFileExW@kernel32.dll stdcall setuponly';
function PathAttributes(FileName: String): LongWord;
  external 'GetFileAttributesW@kernel32.dll stdcall setuponly';
function CreatePackageFolder(FileName: String; SecurityAttributes: THandle): LongInt;
  external 'CreateDirectoryW@kernel32.dll stdcall setuponly';

function PackageDirectory(Param: String): String;
begin
  if PackageFolder = '' then
    Result := ExpandConstant('{app}\versions\{#BuildVersion}')
  else
    Result := ExpandConstant('{app}\versions\') + PackageFolder;
end;

function InventoryName(Param: String): String;
begin
  Result := PackageFolder + '-{#InventoryHash}.inventory';
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode, Attempt: Integer;
  Versions, Candidate: String;
  Attributes: LongWord;
begin
  Result := CustomMessage('ExistingVersion');
  if not FileExists(ExpandConstant('{tmp}\MuckeStageCheck.exe')) then
    ExtractTemporaryFile('MuckeStageCheck.exe');
  if not Exec(ExpandConstant('{tmp}\MuckeStageCheck.exe'),
    '--can-stage {#BuildVersion} "' + ExpandConstant('{app}') + '"',
    ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Exit;
  if ResultCode <> 0 then
    Exit;
  Result := '';
  if PackageFolder <> '' then
    Exit;

  Result := CustomMessage('VersionDirectoryFailed');
  Versions := ExpandConstant('{app}\versions');
  if not ForceDirectories(Versions) then
    Exit;
  Attributes := PathAttributes(Versions);
  if (Attributes = $FFFFFFFF) or ((Attributes and $00000400) <> 0) then
    Exit;

  { Dateireste eines Abbruchs bleiben unberührt. Jeder Versuch besitzt einen
    frisch angelegten Ordner, bevor Inno die erste Paketdatei installiert. }
  for Attempt := 0 to 9999 do
  begin
    Candidate := '{#BuildVersion}';
    if Attempt <> 0 then
      Candidate := Candidate + '-retry-' + IntToStr(Attempt);
    if CreatePackageFolder(Versions + '\' + Candidate, 0) <> 0 then
    begin
      PackageFolder := Candidate;
      Result := '';
      Exit;
    end;
    if PathAttributes(Versions + '\' + Candidate) = $FFFFFFFF then
      Exit;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ResultCode: Integer;
  Installed, Candidate: String;
  Deferred: Boolean;
begin
  if CurStep <> ssPostInstall then
    Exit;
  Installed := ExpandConstant('{app}\MuckeBabyLauncher.exe');
  Candidate := PackageDirectory('') + '\MuckeBabyLauncher.new';
  { Nur ein unbenutzter Starter kann atomar ersetzt werden. Bei laufender
    App schreibt der bisherige Starter selbst den kompatiblen Zustand. }
  Deferred := True;
  if FileCopy(ExpandConstant('{tmp}\MuckeStageCheck.exe'), Candidate, True) then
  begin
    Deferred := ReplaceLauncher(Candidate, Installed, $00000009) = 0;
    if Deferred then
      DeleteFile(Candidate);
  end;
  StageFailed := not Exec(Installed, '--stage ' + PackageFolder,
    ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  if not StageFailed then
    StageFailed := ResultCode <> 0;
  if Deferred and not StageFailed then
    StageFailed := not Exec(PackageDirectory('') + '\MuckeLauncherUpdate.exe',
      '--finish-launcher', PackageDirectory(''), SW_HIDE, ewNoWait, ResultCode);
  if StageFailed then
    SuppressibleMsgBox(CustomMessage('StageFailed'), mbError, MB_OK, IDOK);
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
  if StageFailed then
    Result := 23;
end;

procedure DeinitializeSetup;
begin
  if PackageFolder <> '' then
    RemoveDir(PackageDirectory(''));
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
