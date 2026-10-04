; ---------------------------------------------------------------------------
; Rivulet Mix (Master Audio Mix) - OBS Studio Plugin Installer
;
; Build:
;   "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer\RivuletMixInstaller.iss
;
; Result:
;   release\RivuletMix-<version>-Setup.exe
;
; At startup the user chooses the installation mode:
;   * "All users"   (admin):   plugin goes into the OBS program folder,
;                              default target auto-detected from the registry
;                              (<OBS>\obs-plugins\64bit + <OBS>\data\obs-plugins)
;   * "Current user" (no admin): plugin goes into the per-user plugin folder
;                              OBS 28+ scans automatically:
;                              %APPDATA%\obs-studio\plugins\master-audio-mix
;                              (bin\64bit + data\locale)
;
; Either way the wizard shows a "Select Destination Location" page where the
; user can pick any target directory.
; ---------------------------------------------------------------------------

#define MyAppName "Rivulet Mix"
#define MyAppVersion "1.0.0"

[Setup]
AppId={{B4F9A2E1-3C7D-4E58-9A21-F6D0C8B5A7E3}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion} (OBS Studio Plugin)
AppPublisher=Rivulet Mix Project
AppSupportURL=https://github.com/obsproject/obs-studio
UninstallDisplayName={#MyAppName} (OBS Studio Plugin)

; --- Installation mode ------------------------------------------------------
; Let the user pick "all users" (admin) vs "current user" (no admin) at
; runtime; also selectable via /ALLUSERS resp. /CURRENTUSER on the command line.
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline

; --- Destination selection -------------------------------------------------
; Always show the "Select Destination Location" page and use the chosen
; directory verbatim (do not append a subfolder name).
DisableDirPage=no
AppendDefaultDirName=no
DirExistsWarning=no
DefaultDirName={code:GetDefaultDir}

; --- General ---------------------------------------------------------------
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
; Plugin DLL - destination depends on the installation mode (see code below)
Source: "..\build-msvc\Release\master-audio-mix.dll"; DestDir: "{code:PluginDestDir}"; Flags: ignoreversion
; Locale/data files - destination depends on the installation mode (see code below)
Source: "..\data\*"; DestDir: "{code:DataDestDir}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Run]
Filename: "{code:ObsExePath}"; WorkingDir: "{code:ObsExeDir}"; Description: "{cm:LaunchObs}"; Flags: nowait postinstall skipifsilent; Check: ObsExeExists

[Code]
var
  DefaultObsDir: String;

{ TRUE when installing into the OBS program folder (admin mode) }
function IsSystemInstall(): Boolean;
begin
  Result := IsAdminInstallMode();
end;

{ Detect an existing OBS Studio installation to preselect as default dir }
function FindObsInstallDir(): String;
var
  Value: String;
begin
  Result := '';

  if RegQueryStringValue(HKLM64,
      'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio',
      'InstallLocation', Value) or
     RegQueryStringValue(HKLM32,
      'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio',
      'InstallLocation', Value) or
     RegQueryStringValue(HKCU64,
      'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio',
      'InstallLocation', Value) or
     RegQueryStringValue(HKCU32,
      'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio',
      'InstallLocation', Value) then begin
    Value := RemoveBackslashUnlessRoot(Trim(Value));
    if (Value <> '') and DirExists(Value) then
      Result := Value;
  end;
end;

{ Resolves the initial value of the directory page }
function GetDefaultDir(Param: String): String;
begin
  if IsSystemInstall() then begin
    if DefaultObsDir <> '' then
      Result := DefaultObsDir
    else
      Result := ExpandConstant('{autopf}\obs-studio');
  end else
    Result := ExpandConstant('{userappdata}\obs-studio\plugins\master-audio-mix');
end;

{ DLL destination: OBS program layout vs per-user plugin layout }
function PluginDestDir(Param: String): String;
begin
  if IsSystemInstall() then
    Result := ExpandConstant('{app}\obs-plugins\64bit')
  else
    Result := ExpandConstant('{app}\bin\64bit');
end;

{ Data destination: OBS program layout vs per-user plugin layout }
function DataDestDir(Param: String): String;
begin
  if IsSystemInstall() then
    Result := ExpandConstant('{app}\data\obs-plugins\master-audio-mix')
  else
    Result := ExpandConstant('{app}\data');
end;

function ObsExePath(Param: String): String;
begin
  if IsSystemInstall() then
    Result := ExpandConstant('{app}\bin\64bit\obs64.exe')
  else
    Result := '';
end;

function ObsExeDir(Param: String): String;
begin
  if IsSystemInstall() then
    Result := ExpandConstant('{app}\bin\64bit')
  else
    Result := '';
end;

function ObsExeExists(): Boolean;
begin
  Result := IsSystemInstall() and FileExists(ObsExePath(''));
end;

function InitializeSetup(): Boolean;
begin
  DefaultObsDir := FindObsInstallDir();
  Result := True;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then begin
    if IsSystemInstall() then begin
      { Clean up inside the shared OBS folders (only our own subpaths!) }
      DelTree(ExpandConstant('{app}\data\obs-plugins\master-audio-mix'), True, True, True);
      DeleteFile(ExpandConstant('{app}\obs-plugins\64bit\master-audio-mix.dll'));
    end else
      { Per-user install owns its whole folder - remove it entirely }
      DelTree(ExpandConstant('{app}'), True, True, True);
  end;
end;
