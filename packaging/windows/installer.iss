; LibreConnect Windows Installer Script (Inno Setup 6)
#ifndef AppVersion
  #define AppVersion "0.5.1"
#endif
#ifndef StageDir
  #define StageDir "..\..\dist\win64"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\dist"
#endif

[Setup]
AppId={{8E7B42A1-4D2C-4F6E-9B1A-3C8E9F1A2D50}
AppName=LibreConnect
AppVersion={#AppVersion}
AppVerName=LibreConnect {#AppVersion}
AppPublisher=LibreConnect
AppPublisherURL=https://github.com/amirreza-a2a/libreconnect
AppSupportURL=https://github.com/amirreza-a2a/libreconnect/issues
DefaultDirName={autopf}\LibreConnect
DefaultGroupName=LibreConnect
AllowNoIcons=yes
LicenseFile=..\..\LICENSE
SetupIconFile=..\..\resources\icons\libreconnect.ico
UninstallDisplayIcon={app}\libreconnect.exe
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir={#OutputDir}
OutputBaseFilename=LibreConnect-v{#AppVersion}-win64-setup

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\LibreConnect"; Filename: "{app}\libreconnect.exe"
Name: "{group}\{cm:UninstallProgram,LibreConnect}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\LibreConnect"; Filename: "{app}\libreconnect.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\libreconnect.exe"; Description: "{cm:LaunchProgram,LibreConnect}"; Flags: nowait postinstall skipifsilent
