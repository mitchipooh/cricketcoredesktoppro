; Cricket Core Desktop Pro — Inno Setup Installer Script (Windows 64-bit)
[Setup]
AppName=Cricket Core Desktop Pro
AppVersion=0.1.1
AppPublisher=CricketCore
DefaultDirName={autopf}\Cricket Core Desktop Pro
DefaultGroupName=Cricket Core Desktop Pro
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=CricketCoreDesktopPro-Setup-0.1.1
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "..\build\deploy\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\LICENSE-THIRD-PARTY.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\Cricket Core Desktop Pro"; Filename: "{app}\CricketCoreDesktopPro.exe"
Name: "{autodesktop}\Cricket Core Desktop Pro"; Filename: "{app}\CricketCoreDesktopPro.exe"

[Run]
Filename: "{app}\CricketCoreDesktopPro.exe"; Description: "Launch Cricket Core Desktop Pro"; Flags: nowait postinstall skipifsilent
