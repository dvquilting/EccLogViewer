; Inno Setup script for ECC Memory Error Log Viewer.
; Build with build-installer.bat (or: ISCC.exe installer\EccLogViewer.iss).

#define AppName      "ECC Memory Error Log Viewer"
; Keep AppVersion in sync with project(VERSION) in CMakeLists.txt
#define AppVersion   "1.1.0"
#define AppPublisher "dvquilting"
#define AppURL       "https://github.com/dvquilting/EccLogViewer"
#define AppExe       "EccLogViewer.exe"

[Setup]
AppId={{6B0E4D52-8C1F-4F7A-9E35-2D7C4A1B9E60}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\EccLogViewer
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
; Let the user choose "all users" (admin) or "just me" (no admin needed).
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=Output
OutputBaseFilename=EccLogViewer-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#AppName}
VersionInfoDescription={#AppName} Setup
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; build\deploy is produced by build-windows.bat (the exe plus the Qt runtime from windeployqt)
Source: "..\build\deploy\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
; Remove Qt plugin folders from a previous install so upgrades don't leave stale DLLs
Type: filesandordirs; Name: "{app}\platforms"
Type: filesandordirs; Name: "{app}\styles"
Type: filesandordirs; Name: "{app}\sqldrivers"

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#StringChange(AppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
