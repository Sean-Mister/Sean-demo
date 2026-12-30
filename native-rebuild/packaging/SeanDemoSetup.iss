#ifndef SourceDir
#error SourceDir is required
#endif
#ifndef OutputDir
#error OutputDir is required
#endif
#ifndef SeanVersion
#define SeanVersion "1.2.0"
#endif

[Setup]
AppId={{B8F4EDB1-CA51-40C7-AE39-21E1D80FB845}
AppName=Sean-demo
AppVersion={#SeanVersion}
AppPublisher=Sean-demo contributors
DefaultDirName={localappdata}\Programs\Sean-demo
DefaultGroupName=Sean-demo
OutputDir={#OutputDir}
OutputBaseFilename=Sean-demo-Setup-{#SeanVersion}
SetupIconFile={#SourcePath}\sean-demo.ico
UninstallDisplayIcon={app}\LumeShell.exe
PrivilegesRequired=lowest
CloseApplications=no
RestartApplications=no
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible

[Languages]
Name: "chinesesimp"; MessagesFile: "{#SourcePath}\installer-languages\ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "{#SourceDir}\LumeSetupShutdown.exe"; Flags: dontcopy
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Excludes: "Data\*,Wallpapers\*"

[Dirs]
Name: "{app}\Data"; Permissions: users-modify; Flags: uninsneveruninstall
Name: "{app}\Wallpapers"; Permissions: users-modify; Flags: uninsneveruninstall

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式 / Create desktop shortcut"

[Icons]
Name: "{group}\Sean-demo"; Filename: "{app}\LumeShell.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\Sean-demo"; Filename: "{app}\LumeShell.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\LumeShell.exe"; Description: "运行 Sean-demo / Launch Sean-demo"; Flags: postinstall nowait skipifsilent

[Code]
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ExitCode: Integer;
begin
  Result := '';
  if not FileExists(ExpandConstant('{app}\LumeShell.exe')) then Exit;
  ExtractTemporaryFile('LumeSetupShutdown.exe');
  if not Exec(ExpandConstant('{tmp}\LumeSetupShutdown.exe'),
    '--directory "' + ExpandConstant('{app}\.') + '"',
    ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ExitCode) then
    Result := '无法关闭当前 Sean-demo。请先退出程序，然后重试安装。'
  else if (ExitCode <> 0) and (ExitCode <> 10) then
    Result := '请先退出当前 Sean-demo，然后重试安装。';
end;
