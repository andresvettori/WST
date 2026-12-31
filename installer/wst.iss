; Inno Setup script for WST (Windows ARM64, per-user install, no administrator rights).
; Built by scripts/package-windows.ps1 (GitHub Actions: .github/workflows/build.yml), which stages the files first:
;   iscc /DAppVersion=1.2.3 /DSourceDir=<staged folder> /DOutDir=<output folder> installer\wst.iss
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\dist\WST"
#endif
#ifndef OutDir
  #define OutDir "..\dist"
#endif

[Setup]
AppId={{B77E82A8-3359-485D-BAA9-E69BBE32702F}
AppName=WST
AppVersion={#AppVersion}
AppVerName=WST {#AppVersion}
AppPublisher=Andres Vettori
AppPublisherURL=https://github.com/andresvettori/WST
AppSupportURL=https://github.com/andresvettori/WST/issues
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\WST
DefaultGroupName=WST
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=arm64
ArchitecturesInstallIn64BitMode=arm64
OutputDir={#OutDir}
OutputBaseFilename=WST-{#AppVersion}-arm64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
LicenseFile={#SourceDir}\LICENSE
UninstallDisplayIcon={app}\wst-tray.exe
ChangesAssociations=yes
CloseApplications=yes
RestartApplications=no

[Tasks]
Name: "assoc"; Description: "Open Atari programs and disk images (.PRG .TOS .TTP .APP .ST .MSA .STX) with WST"; GroupDescription: "File types:"
Name: "assoc\default"; Description: "Make WST the default program for them (otherwise it is listed under ""Open with"")"; Flags: unchecked
Name: "autostart"; Description: "Start the WST tray icon when I sign in to Windows"; GroupDescription: "Startup:"; Flags: unchecked
Name: "desktopicon"; Description: "Create a desktop shortcut to the profile selector"; GroupDescription: "Shortcuts:"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{autoprograms}\WST\WST tray icon"; Filename: "{app}\wst-tray.exe"
Name: "{autoprograms}\WST\Start a machine profile"; Filename: "{app}\stexec.exe"; Parameters: "--profiles"
Name: "{autoprograms}\WST\Documentation"; Filename: "{app}\docs\setup.md"
Name: "{autoprograms}\WST\Uninstall WST"; Filename: "{uninstallexe}"
Name: "{autodesktop}\WST profiles"; Filename: "{app}\stexec.exe"; Parameters: "--profiles"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "WST Tray"; ValueData: """{app}\wst-tray.exe"""; Tasks: autostart

[Run]
Filename: "{app}\stexec.exe"; Parameters: "--register --quiet"; Flags: runhidden; Tasks: assoc and not assoc\default
Filename: "{app}\stexec.exe"; Parameters: "--register --default --quiet"; Flags: runhidden; Tasks: assoc\default
Filename: "{app}\wst-tray.exe"; Description: "Start the WST tray icon now"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{app}\stexec.exe"; Parameters: "--unregister --quiet"; Flags: runhidden; RunOnceId: "UnregisterAssociations"

[Code]
// The tray icon and the emulator windows hold files of the install folder: ask to close them before removing.
function InitializeUninstall(): Boolean;
begin
  Result := True;
  if CheckForMutexes('Local\WST.Tray') then
  begin
    MsgBox('The WST tray icon is running. Choose "Exit" from its menu (and close the emulator windows), then run the uninstaller again.', mbInformation, MB_OK);
    Result := False;
  end;
end;

procedure CurrentUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Data: String;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    RegDeleteValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Run', 'WST Tray');
    // Profiles, disk images and settings are the user's data: kept unless asked.
    Data := ExpandConstant('{userappdata}\WST');
    if DirExists(Data) then
      if MsgBox('Also delete your WST settings, profiles and disk-image overlays in' + #13#10 + Data + ' ?' + #13#10#13#10 +
                'Choose No to keep them (a later install finds them again).', mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
        DelTree(Data, True, True, True);
  end;
end;
