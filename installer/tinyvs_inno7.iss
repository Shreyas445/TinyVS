; ============================================================================
; Tiny VS - Official Inno Setup 7 Installer Script
; Ultra-Compressed LZMA2/Ultra64 Package with Uninstaller, Context Menus & CLI
; Open this file in Inno Setup 7 Compiler after running ..\build.bat
; ============================================================================

#define MyAppName      "Tiny VS"
#ifndef MyAppVersion
  #define MyAppVersion "1.2.0"
#endif
#define MyAppPublisher "Tiny VS Open Source Contributors"
#define MyAppURL       "https://github.com/Shreyas445/TinyVS"
#define MyAppExeName   "tinyvs.exe"
; Keep this identity across releases so Setup reuses the original installation.
#define MyAppGuid      "8D4F92A1-6C3E-4B19-9E71-52F0A8C31D07"

[Setup]
AppId={{{#MyAppGuid}}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}/issues
AppUpdatesURL={#MyAppURL}/releases
VersionInfoVersion=1.2.0.0
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion={#MyAppVersion}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
UsePreviousAppDir=yes
UsePreviousGroup=yes
UsePreviousPrivileges=yes
UsePreviousTasks=yes
DisableDirPage=auto
DisableProgramGroupPage=yes
DirExistsWarning=no
UninstallLogMode=append
LicenseFile=..\LICENSE
OutputDir=Output
OutputBaseFilename=TinyVS-Setup-{#MyAppVersion}
SetupIconFile=..\resources\tinyvs.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName}
SetupMutex=TinyVS.Setup.{#MyAppGuid}
AppMutex=TinyVS_SingleInstance_Mutex_v1
CloseApplications=yes
CloseApplicationsFilter={#MyAppExeName}
RestartApplications=yes

; Inno Setup 7 modern architecture & dark-mode dynamic wizard directives
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern dynamic
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog

; Maximum LZMA2 Ultra64 compression for tiny sharable .exe download
Compression=lzma2/ultra64
SolidCompression=yes
LZMAUseSeparateProcess=yes

ChangesAssociations=yes
ChangesEnvironment=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon";     Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "addcontextmenu";  Description: "Add ""Open with Tiny VS"" action to Windows Explorer file and directory context menus"; GroupDescription: "Other:"; Flags: checkedonce
Name: "addtopath";       Description: "Add Tiny VS (tvs) to User PATH"; GroupDescription: "Other:"; Flags: checkedonce

[Files]
Source: "..\dist\tinyvs.exe";        DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\tvs.cmd";           DestDir: "{app}"; Flags: ignoreversion
Source: "..\resources\tinyvs.ico";   DestDir: "{app}"; Flags: ignoreversion
Source: "..\resources\tinyvs.svg";   DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE";                DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md";              DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\tinyvs.ico"; Comment: "Ultra-Lightweight Native Code Editor"
Name: "{autodesktop}\{#MyAppName}";  Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\tinyvs.ico"; Tasks: desktopicon

[Registry]
; "Open with Tiny VS" on any file
Root: HKA; Subkey: "Software\Classes\*\shell\TinyVS"; ValueType: expandsz; ValueName: ""; ValueData: "Open with {#MyAppName}"; Tasks: addcontextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\*\shell\TinyVS"; ValueType: expandsz; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName}"; Tasks: addcontextmenu
Root: HKA; Subkey: "Software\Classes\*\shell\TinyVS\command"; ValueType: expandsz; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: addcontextmenu

; "Open with Tiny VS" on folders
Root: HKA; Subkey: "Software\Classes\Directory\shell\TinyVS"; ValueType: expandsz; ValueName: ""; ValueData: "Open with {#MyAppName}"; Tasks: addcontextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Directory\shell\TinyVS"; ValueType: expandsz; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName}"; Tasks: addcontextmenu
Root: HKA; Subkey: "Software\Classes\Directory\shell\TinyVS\command"; ValueType: expandsz; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%V"""; Tasks: addcontextmenu

; "Open with Tiny VS" inside folder background right-click
Root: HKA; Subkey: "Software\Classes\Directory\Background\shell\TinyVS"; ValueType: expandsz; ValueName: ""; ValueData: "Open with {#MyAppName}"; Tasks: addcontextmenu; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Directory\Background\shell\TinyVS"; ValueType: expandsz; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName}"; Tasks: addcontextmenu
Root: HKA; Subkey: "Software\Classes\Directory\Background\shell\TinyVS\command"; ValueType: expandsz; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%V"""; Tasks: addcontextmenu

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
const
  UninstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{{#MyAppGuid}}_is1';

var
  ExistingInstallDir: string;

function SameDirectory(const Left, Right: string): Boolean;
begin
  Result := CompareText(RemoveBackslashUnlessRoot(Left), RemoveBackslashUnlessRoot(Right)) = 0;
end;

function InitializeSetup(): Boolean;
var
  InstallRoot, OtherRoot: Integer;
begin
  Result := False;
  if IsAdminInstallMode then
  begin
    InstallRoot := HKLM;
    OtherRoot := HKCU;
  end
  else
  begin
    InstallRoot := HKCU;
    OtherRoot := HKLM;
  end;

  if RegKeyExists(InstallRoot, UninstallKey) then
  begin
    RegQueryStringValue(InstallRoot, UninstallKey, 'Inno Setup: App Path', ExistingInstallDir);
    if Trim(ExistingInstallDir) = '' then
      RegQueryStringValue(InstallRoot, UninstallKey, 'InstallLocation', ExistingInstallDir);
    if Trim(ExistingInstallDir) = '' then
    begin
      SuppressibleMsgBox('Setup could not read the current Tiny VS installation folder.', mbError, MB_OK, IDOK);
      Exit;
    end;
  end
  else if RegKeyExists(OtherRoot, UninstallKey) then
  begin
    SuppressibleMsgBox('Tiny VS is already installed in a different scope. Run Setup without an installation-scope override to update it.', mbError, MB_OK, IDOK);
    Exit;
  end;

  Result := True;
end;

procedure InitializeWizard;
begin
  if ExistingInstallDir <> '' then
  begin
    WizardForm.DirEdit.Text := ExistingInstallDir;
    Log('Updating Tiny VS in ' + ExistingInstallDir);
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): string;
begin
  Result := '';
  if (ExistingInstallDir <> '') and not SameDirectory(WizardDirValue, ExistingInstallDir) then
    Result := 'Setup must update the existing Tiny VS installation at ' + ExistingInstallDir + '.';
end;

function PathContainsDirectory(const PathValue, Directory: string): Boolean;
var
  Remaining, Entry: string;
  Separator: Integer;
begin
  Result := False;
  Remaining := PathValue + ';';
  while Remaining <> '' do
  begin
    Separator := Pos(';', Remaining);
    Entry := RemoveQuotes(Trim(Copy(Remaining, 1, Separator - 1)));
    if SameDirectory(Entry, Directory) then
    begin
      Result := True;
      Exit;
    end;
    Delete(Remaining, 1, Separator);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  CurrentPath: string;
  AppDir: string;
begin
  if (CurStep = ssPostInstall) and WizardIsTaskSelected('addtopath') then
  begin
    AppDir := ExpandConstant('{app}');
    if not RegQueryStringValue(HKEY_CURRENT_USER, 'Environment', 'Path', CurrentPath) then
      CurrentPath := '';
    if not PathContainsDirectory(CurrentPath, AppDir) then
    begin
      if (CurrentPath <> '') and (CurrentPath[Length(CurrentPath)] <> ';') then
        CurrentPath := CurrentPath + ';';
      CurrentPath := CurrentPath + AppDir;
      RegWriteExpandStringValue(HKEY_CURRENT_USER, 'Environment', 'Path', CurrentPath);
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  CurrentPath, NewPath, Entry, AppDir: string;
  Separator: Integer;
begin
  if CurUninstallStep = usPostUninstall then
  begin
    AppDir := ExpandConstant('{app}');
    if not RegQueryStringValue(HKEY_CURRENT_USER, 'Environment', 'Path', CurrentPath) then
      Exit;
    NewPath := '';
    while CurrentPath <> '' do
    begin
      Separator := Pos(';', CurrentPath);
      if Separator > 0 then
      begin
        Entry := Copy(CurrentPath, 1, Separator - 1);
        Delete(CurrentPath, 1, Separator);
      end
      else
      begin
        Entry := CurrentPath;
        CurrentPath := '';
      end;
      if (Trim(Entry) <> '') and not SameDirectory(RemoveQuotes(Trim(Entry)), AppDir) then
      begin
        if NewPath <> '' then
          NewPath := NewPath + ';';
        NewPath := NewPath + Entry;
      end;
    end;
    RegWriteExpandStringValue(HKEY_CURRENT_USER, 'Environment', 'Path', NewPath);
  end;
end;
