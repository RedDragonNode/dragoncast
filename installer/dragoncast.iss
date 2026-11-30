; DragonCast installer for Windows (Inno Setup 6)
; Copyright (C) 2026 RedDragonNode - GPL v2 or later
;
; Build (from the repository root, after building RelWithDebInfo):
;   ISCC.exe /DVersion=1.0.0 installer\dragoncast.iss
; Optional: /DBuildDir=<folder with dragoncast.dll> /DOutputDir=<folder>
;
; Installs into C:\ProgramData\obs-studio\plugins\dragoncast (OBS 30+ layout:
; dragoncast.dll next to data\). Users of a portable OBS can choose
; <OBS folder>\plugins\dragoncast instead.

#ifndef Version
  #error Pass the version: ISCC /DVersion=1.2.3 installer\dragoncast.iss
#endif
#ifndef BuildDir
  #define BuildDir "..\build_x64\RelWithDebInfo"
#endif
#ifndef OutputDir
  #define OutputDir "..\release"
#endif

#define Name "DragonCast"
#define Module "dragoncast"

[Setup]
; Never change the AppId: it ties updates and the uninstaller together
AppId={{39A6A00B-FF79-4FC0-BA06-41EE2A0E9F03}
AppName={#Name}
AppVersion={#Version}
AppVerName={#Name} {#Version}
AppPublisher=RedDragonNode
AppPublisherURL=https://github.com/RedDragonNode/dragoncast
AppSupportURL=https://github.com/RedDragonNode/dragoncast/issues
AppUpdatesURL=https://github.com/RedDragonNode/dragoncast/releases
AppCopyright=(C) 2026 RedDragonNode
VersionInfoVersion={#Version}
VersionInfoDescription={#Name} installer
DefaultDirName={commonappdata}\obs-studio\plugins\{#Module}
UsePreviousAppDir=yes
DisableProgramGroupPage=yes
DisableReadyPage=no
PrivilegesRequired=admin
; Only for tests: /CURRENTUSER installs without admin rights
PrivilegesRequiredOverridesAllowed=commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename={#Module}-{#Version}-windows-x64-installer
SetupIconFile=dragoncast.ico
UninstallDisplayIcon={uninstallexe}
UninstallDisplayName={#Name} (OBS plugin)
WizardStyle=modern
WizardImageFile=wizard.bmp,wizard-200.bmp
WizardSmallImageFile=wizard-small.bmp,wizard-small-200.bmp
Compression=lzma2
SolidCompression=yes
LicenseFile=..\LICENSE

[Languages]
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
german.ObsRunning=OBS Studio läuft gerade.%n%nBitte schließe OBS, damit DragonCast installiert werden kann, und klicke dann auf „Wiederholen“.%n%n„Ignorieren“ installiert trotzdem (zum Beispiel wenn das laufende OBS eine andere Installation ist).
english.ObsRunning=OBS Studio is running.%n%nPlease close OBS so DragonCast can be installed, then click "Retry".%n%n"Ignore" installs anyway (for example when the running OBS is a different installation).
german.DirHint=DragonCast wird in den Plugin-Ordner von OBS installiert. Normale OBS-Installation: C:\ProgramData\obs-studio\plugins\dragoncast. Portables OBS: <OBS-Ordner>\plugins\dragoncast.
english.DirHint=DragonCast is installed into the OBS plugins folder. Normal OBS install: C:\ProgramData\obs-studio\plugins\dragoncast. Portable OBS: <OBS folder>\plugins\dragoncast.
german.Finished=Starte OBS Studio neu. Du findest DragonCast unter Werkzeuge → DragonCast-Einstellungen und das Dock unter Docks → DragonCast.%n%nInstalliere auch DragonDock: Es bringt Szenen-Dock, Favoriten, Layouts und das Design.
english.Finished=Restart OBS Studio. You find DragonCast in Tools → DragonCast Settings and its dock in Docks → DragonCast.%n%nInstall DragonDock as well: it brings the scenes dock, favourites, layouts and the theme.

[Messages]
german.SelectDirBrowseLabel=Klicke auf „Weiter“, um fortzufahren.
english.SelectDirBrowseLabel=Click Next to continue.

[InstallDelete]
; Files of an older version that the new one no longer has
Type: filesandordirs; Name: "{app}\data"

[Files]
Source: "{#BuildDir}\{#Module}.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\data\*"; DestDir: "{app}\data"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Code]
function IsObsRunning(): Boolean;
var
  Locator, Service, Processes: Variant;
begin
  Result := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Processes := Service.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name = ''obs64.exe''');
    Result := Processes.Count > 0;
  except
    Result := False;
  end;
end;

procedure InitializeWizard();
begin
  WizardForm.SelectDirLabel.Caption := CustomMessage('DirHint');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Answer: Integer;
begin
  Result := '';
  if WizardSilent() then
    Exit;
  while IsObsRunning() do
  begin
    Answer := MsgBox(CustomMessage('ObsRunning'), mbError, MB_ABORTRETRYIGNORE);
    if Answer = IDABORT then
    begin
      Result := CustomMessage('ObsRunning');
      Exit;
    end;
    if Answer = IDIGNORE then
      Exit;
  end;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
    WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 + CustomMessage('Finished');
end;
