[Setup]
AppId=SonoRoom
AppName=SonoRoom
AppVersion={#AppVersion}
VersionInfoVersion={#AppVersion}
VersionInfoProductName=SonoRoom
VersionInfoProductVersion={#AppVersion}
VersionInfoProductTextVersion={#AppVersion}
DefaultDirName={localappdata}\Programs\SonoRoom
DefaultGroupName=SonoRoom
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
UninstallDisplayIcon={app}\SonoRoom.exe
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
CloseApplications=force
RestartApplications=no
OutputDir=..\dist
OutputBaseFilename=SonoRoom-windows-x64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes

[Files]
Source: "..\build\windows-package\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\SonoRoom"; Filename: "{app}\SonoRoom.exe"

[Registry]
Root: HKCU; Subkey: "Software\Classes\sonoroom"; ValueType: string; ValueData: "URL:SonoRoom"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\sonoroom"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\sonoroom\shell\open\command"; ValueType: string; ValueData: """{app}\SonoRoom.exe"" ""%1"""

[Run]
Filename: "{app}\SonoRoom.exe"; Description: "Open SonoRoom"; Flags: nowait postinstall skipifsilent
