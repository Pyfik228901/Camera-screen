; =============================================================================
; Camera-Screen — Inno Setup 6 Installer Script (Windows 10/11 x64)
; =============================================================================
; Build with:
;   ISCC.exe installer\Camera-Screen.iss
;   ISCC.exe /DBuildDir="..\build-msvc\Release" installer\Camera-Screen.iss
; =============================================================================

#define MyAppName      "Camera-Screen"
#define MyAppVersion   "1.1.0"
#define MyAppPublisher "Water Man"
#define MyAppURL       "https://github.com/Pyfik228901/Camera-screen"
#define MyAppExeName   "Camera-Screen.exe"

#ifndef BuildDir
  #if FileExists("..\build-msvc\Release\Camera-Screen.exe")
    #define BuildDir "..\build-msvc\Release"
  #elif FileExists("..\build\Release\Camera-Screen.exe")
    #define BuildDir "..\build\Release"
  #else
    #define BuildDir "..\build"
  #endif
#endif

[Setup]
AppId={{D9A6E7B4-3F8C-4E1A-9C52-7B4E2D8F1A06}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
LicenseFile=..\LICENSE
SetupIconFile=..\assets\app_icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputDir=..\dist
OutputBaseFilename=Camera-Screen-Setup-{#MyAppVersion}-win64
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
DisableProgramGroupPage=auto
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
russian.ShortcutComment=Запись экрана, голоса и звонков Discord (DirectX 12)
english.ShortcutComment=Screen, voice, and Discord call recorder (DirectX 12)
russian.RemoveAppData=Удалить файлы настроек и журналы Camera-Screen? (Ваши записи останутся нетронутыми.)
english.RemoveAppData=Remove Camera-Screen settings and log files? (Your recordings will not be deleted.)

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#BuildDir}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\assets\*"; DestDir: "{app}\assets"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\shaders\*.hlsl"; DestDir: "{app}\shaders"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; IconFilename: "{app}\assets\app_icon.ico"; Comment: "{cm:ShortcutComment}"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; IconFilename: "{app}\assets\app_icon.ico"; Comment: "{cm:ShortcutComment}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: files; Name: "{app}\camera-screen.log"

[Code]
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  RoamingDir, LocalDir: String;
begin
  if (CurUninstallStep = usPostUninstall) and (not UninstallSilent) then
  begin
    RoamingDir := ExpandConstant('{userappdata}\{#MyAppName}');
    LocalDir   := ExpandConstant('{localappdata}\{#MyAppName}');
    if DirExists(RoamingDir) or DirExists(LocalDir) then
    begin
      if MsgBox(CustomMessage('RemoveAppData'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
      begin
        if DirExists(RoamingDir) then DelTree(RoamingDir, True, True, True);
        if DirExists(LocalDir) then DelTree(LocalDir, True, True, True);
      end;
    end;
  end;
end;
