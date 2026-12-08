; ---------------------------------------------------------------------------
; Rivulet Mix (Master Audio Mix) - OBS Studio Plugin Installer
;
; Build: [Files] packages an installed tree, not the checkout - only there
; does data\manifest.json carry the version the plugin was built with. So
; install the data tree first and pass the same version to ISCC (the
; release workflow passes the tag's):
;
;   cmake --install build-msvc --prefix release\pkg\master-audio-mix
;   "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" /DMyAppVersion=<version> installer\RivuletMixInstaller.iss
;
; Result:
;   release\RivuletMix-<version>-Setup.exe
;
; OBS 33 moved third-party plugins to a single machine-wide layout
; (https://obsproject.com/kb/legacy-plugin-developer-info):
;
;   C:\ProgramData\obs-studio\plugins\<name>\<name>.dll
;   C:\ProgramData\obs-studio\plugins\<name>\data\*
;
; Installing there is the only structure OBS 34 will load, so this installer
; always uses it. The old locations below are still read by OBS 33 (flagged
; "Legacy") and are removed on install/uninstall so an outdated copy cannot
; shadow this one:
;
;   <OBS>\obs-plugins\64bit\<name>.dll      + <OBS>\data\obs-plugins\<name>\
;   C:\ProgramData\obs-studio\plugins\<name>\bin\64bit\<name>.dll
;   %APPDATA%\obs-studio\plugins\<name>\
; ---------------------------------------------------------------------------

#define MyAppName "Rivulet Mix"
; The release workflow passes the tag's version as /DMyAppVersion=..., which
; is then the only version this installer uses. The default below is the
; project's development version (MASTER_MIX_VERSION in CMakeLists.txt) for a
; local build without that switch.
#ifndef MyAppVersion
  #define MyAppVersion "1.1.0"
#endif
#define PluginName "master-audio-mix"

[Setup]
AppId={{B4F9A2E1-3C7D-4E58-9A21-F6D0C8B5A7E3}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion} (OBS Studio Plugin)
AppPublisher=Rivulet Mix Project
AppPublisherURL=https://github.com/thoser666/rivulet-mix
AppSupportURL=https://github.com/thoser666/rivulet-mix/issues
AppUpdatesURL=https://github.com/thoser666/rivulet-mix/releases
UninstallDisplayName={#MyAppName} (OBS Studio Plugin)

; ProgramData is machine-wide, so the installer is admin-only by design.
PrivilegesRequired=admin

; Install straight into the plugin folder; that *is* the destination.
DisableDirPage=yes
AppendDefaultDirName=no
DirExistsWarning=no
DefaultDirName={commonappdata}\obs-studio\plugins\{#PluginName}
; Earlier releases installed into the OBS program folder. Without this, an
; upgrade would silently reuse that directory from the registry and scatter
; the plugin into C:\Program Files\obs-studio.
UsePreviousAppDir=no

WizardStyle=modern
DisableProgramGroupPage=yes
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2/max
SolidCompression=yes
OutputDir=..\release
OutputBaseFilename=RivuletMix-{#MyAppVersion}-Setup

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"

[CustomMessages]
english.LaunchObs=Launch OBS Studio
german.LaunchObs=OBS Studio starten

[Files]
Source: "..\build-msvc\Release\{#PluginName}.dll"; DestDir: "{app}"; Flags: ignoreversion
; From the install tree: data\manifest.json is generated there with the
; version this build was configured with (see the build steps above).
Source: "..\release\pkg\master-audio-mix\data\*"; DestDir: "{app}\data"; Flags: recursesubdirs createallsubdirs ignoreversion
; GPL-2.0-or-later: the licence text travels with the DLL it covers.
Source: "..\release\pkg\master-audio-mix\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Run]
Filename: "{code:ObsExePath}"; WorkingDir: "{code:ObsExeDir}"; Description: "{cm:LaunchObs}"; Flags: nowait postinstall skipifsilent; Check: ObsExeExists

[Code]
var
  ObsDir: String;

const
  ObsUninstallKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio';

{ OBS is installed when its frontend binary is where OBS puts it; the folder
  alone is not enough (an old install can leave one behind). }
function LooksLikeObsDir(const Dir: String): Boolean;
begin
  Result := (Dir <> '') and
    FileExists(AddBackslash(Dir) + 'bin\64bit\obs64.exe');
end;

function CleanDir(const Value: String): String;
begin
  Result := RemoveBackslashUnlessRoot(Trim(Value));
end;

{ Strips a trailing "\bin\64bit\obs64.exe" (DisplayIcon) off a path. }
function DirFromObsExe(const Exe: String): String;
var
  Dir: String;
begin
  Dir := ExtractFileDir(Exe);        { ...\bin\64bit }
  Dir := ExtractFileDir(Dir);        { ...\bin }
  Result := CleanDir(ExtractFileDir(Dir));
end;

function DirFromUninstaller(const Uninstall: String): String;
var
  Exe: String;
begin
  Exe := Trim(Uninstall);
  if (Length(Exe) > 1) and (Exe[1] = '"') then begin
    Delete(Exe, 1, 1);
    if Pos('"', Exe) > 0 then
      Exe := Copy(Exe, 1, Pos('"', Exe) - 1);
  end else begin
    { unquoted: cut at the first space that precedes "-" switches }
    if Pos(' /', Exe) > 0 then
      Exe := Copy(Exe, 1, Pos(' /', Exe) - 1);
  end;
  Result := CleanDir(ExtractFileDir(Exe));
end;

function FindObsInstallDir(): String;
var
  Value: String;
  Candidate: String;
  Candidates: array of String;
  I: Integer;
begin
  Result := '';

  { 1. InstallLocation - what a normal OBS install writes. OBS 33 on Windows
       leaves it empty, so keep going if it is missing or unusable. }
  if RegQueryStringValue(HKLM64, ObsUninstallKey, 'InstallLocation', Value) or
     RegQueryStringValue(HKLM32, ObsUninstallKey, 'InstallLocation', Value) or
     RegQueryStringValue(HKCU64, ObsUninstallKey, 'InstallLocation', Value) or
     RegQueryStringValue(HKCU32, ObsUninstallKey, 'InstallLocation', Value) then
    if LooksLikeObsDir(CleanDir(Value)) then
      Result := CleanDir(Value);

  { 2. DisplayIcon always points at ...\bin\64bit\obs64.exe. }
  if Result = '' then
    if RegQueryStringValue(HKLM64, ObsUninstallKey, 'DisplayIcon', Value) or
       RegQueryStringValue(HKLM32, ObsUninstallKey, 'DisplayIcon', Value) or
       RegQueryStringValue(HKCU64, ObsUninstallKey, 'DisplayIcon', Value) or
       RegQueryStringValue(HKCU32, ObsUninstallKey, 'DisplayIcon', Value) then
      if LooksLikeObsDir(DirFromObsExe(Value)) then
        Result := DirFromObsExe(Value);

  { 3. UninstallString -> ...\uninstall.exe. }
  if Result = '' then
    if RegQueryStringValue(HKLM64, ObsUninstallKey, 'UninstallString', Value) or
       RegQueryStringValue(HKLM32, ObsUninstallKey, 'UninstallString', Value) or
       RegQueryStringValue(HKCU64, ObsUninstallKey, 'UninstallString', Value) or
       RegQueryStringValue(HKCU32, ObsUninstallKey, 'UninstallString', Value) then
      if LooksLikeObsDir(DirFromUninstaller(Value)) then
        Result := DirFromUninstaller(Value);

  { 4. Last resort: the default folders. pf32 is "Program Files (x86)". }
  if Result = '' then begin
    SetArrayLength(Candidates, 4);
    Candidates[0] := ExpandConstant('{pf32}\obs-studio');
    Candidates[1] := ExpandConstant('{pf64}\obs-studio');
    Candidates[2] := ExpandConstant('{pf}\obs-studio');
    Candidates[3] := ExpandConstant('{sd}\obs-studio');
    for I := 0 to GetArrayLength(Candidates) - 1 do begin
      Candidate := CleanDir(Candidates[I]);
      if (Result = '') and LooksLikeObsDir(Candidate) then
        Result := Candidate;
    end;
  end;
end;

{ Removes the copies OBS 33 still accepts as "legacy", so the new one is the
  only installation left behind. }
procedure RemoveLegacyCopies();
begin
  if ObsDir <> '' then begin
    DeleteFile(ObsDir + '\obs-plugins\64bit\{#PluginName}.dll');
    DelTree(ObsDir + '\data\obs-plugins\{#PluginName}', True, True, True);
  end;

  DelTree(ExpandConstant('{commonappdata}\obs-studio\plugins\{#PluginName}\bin'),
    True, True, True);
  DelTree(ExpandConstant('{userappdata}\obs-studio\plugins\{#PluginName}'),
    True, True, True);
end;

function ObsExePath(Param: String): String;
begin
  Result := ObsDir + '\bin\64bit\obs64.exe';
end;

function ObsExeDir(Param: String): String;
begin
  Result := ObsDir + '\bin\64bit';
end;

function ObsExeExists(): Boolean;
begin
  Result := (ObsDir <> '') and FileExists(ObsExePath(''));
end;

function InitializeSetup(): Boolean;
begin
  ObsDir := FindObsInstallDir();
  Result := True;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    RemoveLegacyCopies();
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then begin
    // Never DelTree the whole {app} folder: if the destination was ever
    // misconfigured (an older release installed into the OBS program folder
    // and the registry kept that path), deleting the whole tree would take
    // OBS with it. Remove only what this plugin owns; Inno has already
    // removed the files it installed, so this is limited to leftovers.
    DeleteFile(ExpandConstant('{app}\{#PluginName}.dll'));
    DelTree(ExpandConstant('{app}\data'), True, True, True);
    RemoveDir(ExpandConstant('{app}'));

    RemoveLegacyCopies();
  end;
end;
