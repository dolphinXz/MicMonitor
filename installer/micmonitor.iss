; Inno Setup script for MicMonitor.
; Build (after configuring/building the project into ..\build):
;   iscc installer\micmonitor.iss
; The script expects MicMonitor.exe (and optionally micmonitor_cli.exe) in ..\build.

#define MyAppName "MicMonitor"
#define MyAppVersion "1.0.0"
#define MyAppExeName "MicMonitor.exe"

[Setup]
AppId={{8B7C3F1E-2A4D-4E6B-9C1F-5D0A7B2E8C34}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher=MicMonitor
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
OutputDir=..\dist
OutputBaseFilename=MicMonitor-{#MyAppVersion}-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayIcon={app}\{#MyAppExeName}

[Tasks]
Name: "desktopicon"; Description: "创建桌面快捷方式"; GroupDescription: "附加任务:"

[Files]
Source: "..\build\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\micmonitor_cli.exe"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "启动 {#MyAppName}"; Flags: nowait postinstall skipifsilent
