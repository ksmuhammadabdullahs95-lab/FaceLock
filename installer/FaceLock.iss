; Inno Setup 6 -> dist\FaceLock-Setup.exe     (build with: iscc installer\FaceLock.iss)
#define AppVer "2.0.0"
#define Bin "..\build\out\Release"

[Setup]
AppId={{B4F1C3A0-6E52-4B7D-9A3E-FACE10C4A001}
AppName=FaceLock
AppVersion={#AppVer}
AppVerName=FaceLock {#AppVer}
AppPublisher=FaceLock
DefaultDirName={autopf}\FaceLock
DefaultGroupName=FaceLock
DisableProgramGroupPage=yes
OutputDir=..\dist
OutputBaseFilename=FaceLock-Setup
SetupIconFile=..\assets\FaceLock.ico
UninstallDisplayIcon={app}\FaceLock.exe
UninstallDisplayName=FaceLock
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
MinVersion=10.0.17763
CloseApplications=yes
RestartApplications=no
VersionInfoVersion={#AppVer}.0
VersionInfoDescription=FaceLock Setup

[Files]
Source: "{#Bin}\FaceLockProvider.dll"; DestDir: "{app}"; Flags: regserver restartreplace uninsrestartdelete ignoreversion
Source: "{#Bin}\FaceLockAuth.exe";     DestDir: "{app}"; Flags: restartreplace uninsrestartdelete ignoreversion
Source: "{#Bin}\FaceLock.exe";         DestDir: "{app}"; Flags: ignoreversion
Source: "..\models\*.onnx";            DestDir: "{app}\models"; Flags: ignoreversion
Source: "recovery\*.cmd";              DestDir: "{app}\recovery"; Flags: ignoreversion
Source: "..\docs\SECURITY.md";         DestDir: "{app}\docs"; Flags: ignoreversion
Source: "..\docs\RECOVERY.md";         DestDir: "{app}\docs"; Flags: ignoreversion
Source: "..\README.md";                DestDir: "{app}\docs"; Flags: ignoreversion

[Registry]
Root: HKLM; Subkey: "SOFTWARE\FaceLock"; ValueType: dword; ValueName: "Enabled"; ValueData: "1"; Flags: createvalueifdoesntexist uninsdeletekey

[Icons]
Name: "{autoprograms}\FaceLock"; Filename: "{app}\FaceLock.exe"; Comment: "Register your face and manage Face Sign-in"
Name: "{autoprograms}\FaceLock Recovery Help"; Filename: "{app}\docs\RECOVERY.md"

[Run]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -Command ""try {{ Checkpoint-Computer -Description 'Before FaceLock' -RestorePointType MODIFY_SETTINGS }} catch {{}}"""; Flags: runhidden; StatusMsg: "Creating a restore point..."
Filename: "{app}\FaceLock.exe"; Parameters: "--init"; Flags: runhidden; StatusMsg: "Securing the data folder..."
Filename: "{app}\FaceLock.exe"; Description: "Open FaceLock and register my face"; Flags: postinstall nowait skipifsilent

[UninstallRun]
; wipes saved credentials (LSA secrets), the credential-protection key and all face data
Filename: "{app}\FaceLock.exe"; Parameters: "--purge"; Flags: runhidden; RunOnceId: "PurgeFaceLockData"

[Messages]
FinishedRestartLabel=To finish removing the sign-in component, Windows needs to restart.

[Code]
function InitializeSetup(): Boolean;
begin
  Result := True;
  if WizardSilent then Exit;
  if MsgBox('FaceLock adds a "Face Unlock" option to the Windows sign-in screen.' + #13#10#13#10 +
            'Your PIN, password and Windows Hello keep working as the fallback. Windows will not be changed apart from adding this option, ' +
            'and a restore point is created first.' + #13#10#13#10 +
            'Tip: note the recovery steps in the installed RECOVERY.md before you rely on it.' + #13#10#13#10 + 'Continue?',
            mbConfirmation, MB_YESNO) = IDNO then
    Result := False;
end;
