; The Terminator: Future Shock - PC native: installer
; Build: make release   (ISCC installer\tfshock.iss -> installer\Output\Terminator-Future-Shock-PC-Native-Setup.exe)
; The player supplies their own copy of the game: the CD image (.ccd/.img, .iso, .cue/.bin, .nrg) or a
; drive/folder with the disc, plus Bethesda's 1.30 update (TFS130.EXE or the zip it came in) - or a game
; folder that is already version 1.30 (its SHOCK.EXE).  Setup has the game build its folder from that
; (tfshock.exe --import, src/game/import.c; the 1.30 update is applied by src/game/rtpatch.c).
; No game data is in the installer.
; Silent install: Terminator-Future-Shock-PC-Native-Setup.exe /VERYSILENT /GAMECOPY="C:\path\terminator.ccd" /UPDATE="C:\path\TFS130.EXE"

#define AppName "The Terminator: Future Shock - PC native"
#define AppVersion "1.0"

[Setup]
AppId={{5C1E8A47-2D93-4B6E-9F31-7A0B6E4C2D51}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=kingzmanh
DefaultDirName={autopf}\Terminator Future Shock - PC native
DefaultGroupName=Terminator Future Shock - PC native
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
OutputBaseFilename=Terminator-Future-Shock-PC-Native-Setup
UninstallDisplayIcon={app}\tfshock.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes

[Tasks]
Name: desktopicon; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"

[Files]
Source: "..\build\release\tfshock.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\README.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\The Terminator - Future Shock"; Filename: "{app}\tfshock.exe"; IconFilename: "{app}\game\hd\SHOCK.ICO"
Name: "{group}\Read me"; Filename: "{app}\README.md"
Name: "{group}\Uninstall"; Filename: "{uninstallexe}"
Name: "{autodesktop}\The Terminator - Future Shock"; Filename: "{app}\tfshock.exe"; IconFilename: "{app}\game\hd\SHOCK.ICO"; Tasks: desktopicon

[Run]
Filename: "{app}\tfshock.exe"; Description: "Play The Terminator: Future Shock now"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; the game folder (built from your CD, with your saved games) stays; the runtime's own files go
Type: files; Name: "{app}\tfshock.log"
Type: files; Name: "{app}\tfshock_pc.ini"
Type: filesandordirs; Name: "{app}\shots"

[Code]
var
  CopyPage: TInputFileWizardPage;

function IsGameExe(const F: String): Boolean;
begin
  Result := CompareText(ExtractFileName(F), 'SHOCK.EXE') = 0;
end;

{ a SHOCK.EXE that is already version 1.30 needs no update }
function IsV130(const F: String): Boolean;
var
  Size: Integer;
begin
  Result := IsGameExe(F) and FileSize(F, Size) and (Size = 1579672);
end;

function InitializeSetup: Boolean;
begin
  Result := True;
  { a silent install must be told where the game is, or it stops here }
  if WizardSilent and not FileExists(ExpandConstant('{param:GAMECOPY|}')) then begin
    Log('Silent install needs /GAMECOPY= (the CD image, or SHOCK.EXE of a 1.30 game folder) and /UPDATE= (TFS130.EXE) for the CD.');
    Result := False;
  end;
end;

procedure InitializeWizard;
begin
  CopyPage := CreateInputFilePage(wpSelectDir,
    'Your copy of the game',
    'The game runs from your own Terminator: Future Shock CD.',
    'Pick the CD image (.ccd, .img, .iso, .cue, .bin or .nrg) or SHOCK.EXE on the disc.' + #13#10 +
    'The CD is version 1.0: also pick Bethesda''s official 1.30 update (TFS130.EXE, or the .zip it came in); ' +
    'setup applies it. A game folder that is already 1.30 (its SHOCK.EXE) needs no update.' + #13#10 +
    'Everything is copied into the game folder, so the CD is never needed again.');
  CopyPage.Add('CD image or SHOCK.EXE:', 'Terminator: Future Shock (*.ccd;*.img;*.iso;*.cue;*.bin;*.nrg;SHOCK.EXE)|*.ccd;*.img;*.iso;*.cue;*.bin;*.nrg;SHOCK.EXE|All files|*.*', '.ccd');
  CopyPage.Add('The 1.30 update (TFS130.EXE or its .zip):', 'The 1.30 update (TFS130.EXE;*.zip)|TFS130.EXE;*.zip|All files|*.*', '.exe');
  CopyPage.Values[0] := ExpandConstant('{param:GAMECOPY|}');
  CopyPage.Values[1] := ExpandConstant('{param:UPDATE|}');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = CopyPage.ID then begin
    Log('Game copy: [' + CopyPage.Values[0] + '] update: [' + CopyPage.Values[1] + ']');
    if not FileExists(CopyPage.Values[0]) then begin
      MsgBox('Please pick your Terminator: Future Shock CD image, or SHOCK.EXE on the disc or in a game folder.', mbError, MB_OK);
      Result := False;
    end else if not IsV130(CopyPage.Values[0]) and not FileExists(CopyPage.Values[1]) then begin
      MsgBox('The CD is version 1.0, and this port is built on version 1.30.' + #13#10 +
             'Please also pick Bethesda''s 1.30 update: TFS130.EXE, or the .zip it came in.', mbError, MB_OK);
      Result := False;
    end;
  end;
end;

function ImportError(Code: Integer): String;
begin
  case Code of
    2: Result := 'That file could not be read as a CD image or folder.';
    3: Result := 'That is not the Terminator: Future Shock CD.';
    7: Result := 'The CD is version 1.0 and needs the 1.30 update (TFS130.EXE).';
    8: Result := 'The update file is not the official 1.30 update (TFS130.EXE, 3/29/96).';
    9: Result := 'The 1.30 update could not be applied to these files.';
    10: Result := 'That game folder is not version 1.0 or 1.30.';
  else
    Result := 'The game could not be copied (error ' + IntToStr(Code) + ').';
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  App, Args: String;
begin
  if CurStep = ssPostInstall then begin
    App := ExpandConstant('{app}');
    WizardForm.StatusLabel.Caption := 'Copying the game from your CD and applying the 1.30 update...';
    Args := '--import "' + CopyPage.Values[0] + '"';
    if CopyPage.Values[1] <> '' then Args := Args + ' --patch "' + CopyPage.Values[1] + '"';
    if not Exec(App + '\tfshock.exe', Args, App, SW_HIDE, ewWaitUntilTerminated, Code) then
      Code := -1;
    if Code <> 0 then
      SuppressibleMsgBox(ImportError(Code) + #13#10 + '(details in tfshock.log)' + #13#10 +
             'The game will ask for your copy again when it starts.', mbError, MB_OK, IDOK);
  end;
end;
