#define AppName "ZL World Editor"
#define AppExe "ZL World Editor.exe"

[Setup]
#ifdef DeltaSource
UsePreviousAppDir=yes
#endif
AppId={{50EA4CC7-16C7-4CB4-90A0-ACE438A79E6D}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Zakkey250
AppPublisherURL=https://github.com/Zakkey250/ZL.World.Editor
DefaultDirName={localappdata}\Programs\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\{#AppExe}
CloseApplications=yes
RestartApplications=no
LicenseFile={#SourceDir}\LICENSE.txt
SetupIconFile={#SetupIcon}
Compression=lzma2/fast
SolidCompression=yes
OutputDir={#OutputDir}
OutputBaseFilename=ZL-World-Editor-Setup-win-x64
WizardStyle=modern

[Languages]
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
ja.DesktopShortcut=デスクトップにショートカットを作成
en.DesktopShortcut=Create a desktop shortcut
ja.WebViewFailure=Microsoft Edge WebView2 Runtime のインストールに失敗しました。ネットワーク接続を確認し、再度セットアップを実行してください。
ja.DeltaBaseRequired=この更新を適用できる ZL World Editor のインストール先を選択してください。初回は統合セットアップを使用してください。
en.DeltaBaseRequired=Select a supported ZL World Editor installation. Use the integrated setup for a first installation.
en.WebViewFailure=Could not install Microsoft Edge WebView2 Runtime. Check your internet connection and run Setup again.

[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopShortcut}"; Flags: unchecked

[Dirs]
Name: "{app}\module\unpacker"; Flags: uninsneveruninstall
Name: "{app}\module\converter"; Flags: uninsneveruninstall
Name: "{app}\plugins"; Flags: uninsneveruninstall

[Files]
#ifdef DeltaSource
Source: "{#DeltaSource}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
#else
#ifdef UpdateCompatible
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "__pycache__\*,*.pyc,unins*.exe,unins*.dat,module\unpacker\W2C\*,module\unpacker\Undercover\*,module\converter\W2CtoMW\*,module\converter\UndercovertoMW\*"
Source: "{#SourceDir}\module\converter\W2CtoMW\_engine\_internal\bin\*"; DestDir: "{app}\module\converter\W2CtoMW\_engine\_internal\bin"; Flags: ignoreversion recursesubdirs createallsubdirs uninsneveruninstall; Check: HasMatchingBetaEngine
#else
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "__pycache__\*,*.pyc,unins*.exe,unins*.dat"
#endif
#endif
Source: "{#Bootstrapper}"; DestName: "MicrosoftEdgeWebview2Setup.exe"; Flags: dontcopy

[Icons]
Name: "{userprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"
Name: "{userdesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent; Check: IsManualInstall
Filename: "{app}\{#AppExe}"; Flags: nowait runasoriginaluser; Check: IsEditorUpdate

[Code]
const
  WebViewClient = 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';

#ifdef UpdateCompatible
function HasMatchingBetaEngine: Boolean;
var
  Manifest: String;
begin
  Manifest := ExpandConstant('{app}\module\converter\W2CtoMW\_engine\baseline-files.json');
  Result := FileExists(Manifest) and
    (CompareText(GetSHA256OfFile(Manifest), '71D20A6401094E6661EE9D4B8F35855E1AC67990DCC7693E41F153F2EC64C21A') = 0);
end;
#endif
function IsEditorUpdate: Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/ZLUPDATE') = 0 then
      Result := True;
end;

function IsManualInstall: Boolean;
begin
  Result := not IsEditorUpdate;
end;

function HasWebView2: Boolean;
var
  Version: String;
begin
  Result :=
    (RegQueryStringValue(HKLM32, WebViewClient, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0')) or
    (RegQueryStringValue(HKCU, WebViewClient, 'pv', Version) and (Version <> '') and (Version <> '0.0.0.0'));
end;

#ifdef DeltaSource
function SupportedDeltaBase: Boolean;
var
  InstalledVersion, InstalledDir, TargetDir: String;
begin
  TargetDir := RemoveBackslashUnlessRoot(ExpandConstant('{app}'));
  Result := False;
  if not RegQueryStringValue(HKCU,
    'Software\Microsoft\Windows\CurrentVersion\Uninstall\{50EA4CC7-16C7-4CB4-90A0-ACE438A79E6D}_is1',
    'InstallLocation', InstalledDir) then Exit;
  if CompareText(RemoveBackslashUnlessRoot(InstalledDir), TargetDir) <> 0 then Exit;
  if not FileExists(AddBackslash(TargetDir) + '{#AppExe}') then Exit;
  InstalledVersion := Uppercase(GetSHA256OfFile(AddBackslash(TargetDir) + '{#AppExe}'));
  Result := Pos('|' + InstalledVersion + '|', '{#DeltaBaseHashes}') > 0;
end;
#endif

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ExitCode: Integer;
  Bootstrapper: String;
begin
  Result := '';
#ifdef DeltaSource
  if not SupportedDeltaBase then begin
    Result := CustomMessage('DeltaBaseRequired');
    Exit;
  end;
#endif
  if HasWebView2 then Exit;
  ExtractTemporaryFile('MicrosoftEdgeWebview2Setup.exe');
  Bootstrapper := ExpandConstant('{tmp}\MicrosoftEdgeWebview2Setup.exe');
  if not Exec(Bootstrapper, '/silent /install', '', SW_HIDE, ewWaitUntilTerminated, ExitCode) or
     (ExitCode <> 0) or not HasWebView2 then
    Result := CustomMessage('WebViewFailure');
end;
