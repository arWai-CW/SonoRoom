[Setup]
AppId=SonoRoom
AppName=SonoRoom
AppVersion={#AppVersion}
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
CloseApplications=yes
RestartApplications=no
OutputDir=..\dist
OutputBaseFilename=SonoRoom-windows-x64-setup
Compression=lzma2
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "..\build\windows-package\*"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\SonoRoom"; Filename: "{app}\SonoRoom.exe"

[Run]
Filename: "{app}\SonoRoom.exe"; Description: "Open SonoRoom"; Flags: nowait postinstall skipifsilent
