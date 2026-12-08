; Inno Setup script for Unforgettable.
; The packaging script supplies UNFORGETTABLE_VERSION, UNFORGETTABLE_ARCH,
; UNFORGETTABLE_SOURCE_EXE, UNFORGETTABLE_OUTPUT_DIR and UNFORGETTABLE_OUTPUT_BASE.

#define MyAppName "Unforgettable"
#define MyAppPublisher "iyesska"
#define MyAppURL "https://github.com/iyesska/unforgettable"
#define MyAppExeName "Unforgettable.exe"

#define MyAppVersion GetEnv("UNFORGETTABLE_VERSION")
#if MyAppVersion == ""
  #define MyAppVersion "0.0.0"
#endif

#define MyAppArch GetEnv("UNFORGETTABLE_ARCH")
#define MySourceExe GetEnv("UNFORGETTABLE_SOURCE_EXE")
#define MyOutputDir GetEnv("UNFORGETTABLE_OUTPUT_DIR")
#define MyOutputBase GetEnv("UNFORGETTABLE_OUTPUT_BASE")

[Setup]
AppId={{56F714C3-EA6C-4DB9-8C52-ADE7EDDF21D1}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
VersionInfoVersion={#MyAppVersion}.0
DefaultDirName={localappdata}\Programs\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir={#MyOutputDir}
OutputBaseFilename={#MyOutputBase}
SetupIconFile=..\assets\icons\unforgettable.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no
LicenseFile=..\LICENSE
#if MyAppArch == "arm64"
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
#else
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#MySourceExe}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\assets\fonts\OFL.txt"; DestDir: "{app}"; DestName: "Manrope-OFL.txt"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
