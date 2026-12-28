; CoMac Unified Windows Installer (Inno Setup 6/7)
; Supports both Windows x64 and Windows x86 (32-bit)

#define MyAppName      "CoMac"
#ifndef MyAppVersion
#define MyAppVersion   "0.2.0"
#endif
#define MyAppPublisher "CoMac Project"
#define MyAppURL       "https://github.com/testednation/CoMac"
#define MyAppExeName   "comac.exe"

[Setup]
AppId={{8D6B2A4E-7C91-4E5B-9E20-3F7A1C5D2B10}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
AllowNoIcons=yes
OutputDir=..\build\release
OutputBaseFilename=CoMac-{#MyAppVersion}-Setup
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible x86compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequiredOverridesAllowed=dialog
ChangesEnvironment=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "addtopath"; Description: "Add CoMac to system/user PATH"; GroupDescription: "Additional tasks:"
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; Native primary binary installed directly to {app}\comac.exe based on host OS bitness
Source: "..\build\x64\comac.exe"; DestDir: "{app}"; DestName: "comac.exe"; Check: Is64BitInstallMode; Flags: ignoreversion
Source: "..\build\x86\comac.exe"; DestDir: "{app}"; DestName: "comac.exe"; Check: not Is64BitInstallMode; Flags: ignoreversion

; Also ship both x64 and x86 binaries under bin\ for cross-testing
Source: "..\build\x64\comac.exe"; DestDir: "{app}\bin\x64"; Flags: ignoreversion
Source: "..\build\x64\mk_macho.exe"; DestDir: "{app}\bin\x64"; Flags: ignoreversion
Source: "..\build\x86\comac.exe"; DestDir: "{app}\bin\x86"; Flags: ignoreversion
Source: "..\build\x86\mk_macho.exe"; DestDir: "{app}\bin\x86"; Flags: ignoreversion

; Test Mach-O CLI & Universal GUI .app bundle fixtures
Source: "..\build\fixtures\*"; DestDir: "{app}\fixtures"; Flags: ignoreversion recursesubdirs createallsubdirs

; Ring-0 driver source, passage ASM, INF, and install scripts
Source: "..\driver\*"; DestDir: "{app}\driver"; Flags: ignoreversion
Source: "..\scripts\*"; DestDir: "{app}\scripts"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\VERSION"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\CoMac Demo App (GUI)"; Filename: "{app}\comac.exe"; Parameters: "--sim run ""{app}\fixtures\CoMacDemo.app"""; WorkingDir: "{app}"
Name: "{group}\CoMac Self-Test"; Filename: "cmd.exe"; Parameters: "/k """"{app}\comac.exe"" --sim selftest"""; WorkingDir: "{app}"
Name: "{group}\CoMac README"; Filename: "{app}\README.md"
Name: "{group}\{cm:UninstallProgram,{#MyAppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\CoMac Demo App"; Filename: "{app}\comac.exe"; Parameters: "--sim run ""{app}\fixtures\CoMacDemo.app"""; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "cmd.exe"; Parameters: "/c """"{app}\comac.exe"" --sim --headless selftest"""; Description: "Run CoMac cooperative self-test"; Flags: nowait postinstall skipifsilent

[Code]
procedure GetEnvKey(var RootKey: Integer; var SubKey: string);
begin
  if IsAdminInstallMode then
  begin
    RootKey := HKEY_LOCAL_MACHINE;
    SubKey := 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment';
  end
  else
  begin
    RootKey := HKEY_CURRENT_USER;
    SubKey := 'Environment';
  end;
end;

function PathContainsDir(const PathStr, Dir: string): Boolean;
var
  Haystack, Needle: string;
begin
  Haystack := ';' + Lowercase(PathStr) + ';';
  Needle := ';' + Lowercase(Dir) + ';';
  Result := Pos(Needle, Haystack) > 0;
end;

procedure RemoveDirFromPath(const Dir: string);
var
  OldPath, NewPath, Entry: string;
  RootKey, P: Integer;
  SubKey, Rem, LowerDir: string;
begin
  GetEnvKey(RootKey, SubKey);
  if not RegQueryStringValue(RootKey, SubKey, 'Path', OldPath) then
    Exit;

  LowerDir := Lowercase(Dir);
  NewPath := '';
  Rem := OldPath;
  while Rem <> '' do
  begin
    P := Pos(';', Rem);
    if P > 0 then
    begin
      Entry := Copy(Rem, 1, P - 1);
      Delete(Rem, 1, P);
    end
    else
    begin
      Entry := Rem;
      Rem := '';
    end;
    if (Entry <> '') and (Lowercase(Entry) <> LowerDir) then
    begin
      if NewPath <> '' then
        NewPath := NewPath + ';' + Entry
      else
        NewPath := Entry;
    end;
  end;

  if NewPath <> OldPath then
    RegWriteExpandStringValue(RootKey, SubKey, 'Path', NewPath);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  OldPath, NewPath, AppDir: string;
  RootKey: Integer;
  SubKey: string;
begin
  if (CurStep = ssPostInstall) and WizardIsTaskSelected('addtopath') then
  begin
    AppDir := ExpandConstant('{app}');
    GetEnvKey(RootKey, SubKey);

    if not RegQueryStringValue(RootKey, SubKey, 'Path', OldPath) then
      OldPath := '';

    if not PathContainsDir(OldPath, AppDir) then
    begin
      if (OldPath <> '') and (OldPath[Length(OldPath)] <> ';') then
        NewPath := OldPath + ';' + AppDir
      else
        NewPath := OldPath + AppDir;
      RegWriteExpandStringValue(RootKey, SubKey, 'Path', NewPath);
    end;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
    RemoveDirFromPath(ExpandConstant('{app}'));
end;
