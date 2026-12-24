; Inno Setup script for the Driftline installer (Inno Setup 6.3 or later).
; Made by "build.ps1 -Package", which hands over three values:
;   iscc /DAppVersion=0.2.0 /DAppFiles=<the portable folder> /DOutput=<where the installer goes> driftline.iss
; It installs for the person running it, so it never asks for an administrator password.

#ifndef AppVersion
  #error AppVersion is not set. Run build.ps1 -Package instead of compiling this file directly.
#endif
#ifndef AppFiles
  #error AppFiles is not set. Run build.ps1 -Package instead of compiling this file directly.
#endif
#ifndef Output
  #error Output is not set. Run build.ps1 -Package instead of compiling this file directly.
#endif

[Setup]
; AppId names this app to Windows for upgrades and removal. Never change it.
AppId={{ABC6651A-6379-4F34-9BC2-7709F9EE2928}
AppName=Driftline
AppVersion={#AppVersion}
AppVerName=Driftline {#AppVersion}
AppPublisher=Driftline
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\Driftline
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
ChangesAssociations=yes
WizardStyle=modern
SetupIconFile=..\icons\driftline.ico
UninstallDisplayName=Driftline
UninstallDisplayIcon={app}\driftline.exe
OutputDir={#Output}
OutputBaseFilename=Driftline-{#AppVersion}-windows-x64-setup
Compression=lzma2
SolidCompression=yes

[Tasks]
Name: "drawings"; Description: "Open .drift drawings with Driftline when I double-click them"
Name: "desktopicon"; Description: "Put a Driftline icon on the desktop"; Flags: unchecked

[Files]
Source: "{#AppFiles}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Driftline"; Filename: "{app}\driftline.exe"
Name: "{autodesktop}\Driftline"; Filename: "{app}\driftline.exe"; Tasks: desktopicon

[Registry]
; Double-clicking a .drift file starts Driftline with that file. Removed again when Driftline is uninstalled.
Root: HKA; Subkey: "Software\Classes\.drift"; ValueType: string; ValueName: ""; ValueData: "Driftline.Drawing"; Flags: uninsdeletevalue uninsdeletekeyifempty; Tasks: drawings
Root: HKA; Subkey: "Software\Classes\Driftline.Drawing"; ValueType: string; ValueName: ""; ValueData: "Driftline drawing"; Flags: uninsdeletekey; Tasks: drawings
Root: HKA; Subkey: "Software\Classes\Driftline.Drawing\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\driftline.exe,0"; Tasks: drawings
Root: HKA; Subkey: "Software\Classes\Driftline.Drawing\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\driftline.exe"" ""%1"""; Tasks: drawings

[Run]
Filename: "{app}\driftline.exe"; Description: "Start Driftline now"; Flags: nowait postinstall skipifsilent
