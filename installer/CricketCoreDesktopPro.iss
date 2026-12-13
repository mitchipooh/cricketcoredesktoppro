; Cricket Core Desktop Pro — Inno Setup Installer Script (Windows 64-bit)
[Setup]
AppName=Cricket Core Desktop Pro
AppVersion=0.1.2
AppPublisher=CricketCore
DefaultDirName={autopf}\Cricket Core Desktop Pro
DefaultGroupName=Cricket Core Desktop Pro
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=Cricket Core Desktop Pro Setup 0.1.2
SetupIconFile=app_icon.ico
UninstallDisplayIcon={app}\assets\app_icon.ico
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "..\build\deploy\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\LICENSE-THIRD-PARTY.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Cricket Core Desktop Pro"; Filename: "{app}\CricketCoreDesktopPro.exe"; IconFilename: "{app}\assets\app_icon.ico"
Name: "{autodesktop}\Cricket Core Desktop Pro"; Filename: "{app}\CricketCoreDesktopPro.exe"; IconFilename: "{app}\assets\app_icon.ico"

[Run]
Filename: "{app}\CricketCoreDesktopPro.exe"; Description: "Launch Cricket Core Desktop Pro"; Flags: nowait postinstall skipifsilent
