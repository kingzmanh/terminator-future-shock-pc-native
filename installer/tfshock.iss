; The Terminator: Future Shock - PC native: installer
; Build: make release   (ISCC installer\tfshock.iss -> installer\Output\Terminator-Future-Shock-PC-Native-Setup.exe)
; Needs Bethesda's official 1.30 update at gamedata\TFS130.EXE (not in the repository; 499,545 bytes, CRC32 e3e79b22).
; The player supplies their own copy of the game: the CD image (.ccd/.img, .iso, .cue/.bin, .nrg), SHOCK.EXE
; on the disc, or SHOCK.EXE of a game folder that is already version 1.30.  Setup has the game build its folder
; from that (tfshock.exe --import, src/game/import.c) and applies the bundled 1.30 update (src/game/rtpatch.c).
; Silent install: Terminator-Future-Shock-PC-Native-Setup.exe /VERYSILENT /GAMECOPY="C:\path\terminator.ccd"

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
Source: "..\gamedata\TFS130.EXE"; DestDir: "{tmp}"; Flags: deleteafterinstall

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

function InitializeSetup: Boolean;
begin
  Result := True;
  { a silent install must be told where the game is, or it stops here }
  if WizardSilent and not FileExists(ExpandConstant('{param:GAMECOPY|}')) then begin
    Log('Silent install needs /GAMECOPY= (the CD image, or SHOCK.EXE on the disc or in a game folder).');
    Result := False;
  end;
end;

procedure InitializeWizard;
begin
  CopyPage := CreateInputFilePage(wpSelectDir,
    'Your copy of the game',
    'The game runs from your own Terminator: Future Shock CD.',
    'Pick the CD image (.ccd, .img, .iso, .cue, .bin or .nrg), or SHOCK.EXE on the disc or in a game folder.' + #13#10 +
    'Setup copies it into the game folder (so the CD is never needed again) and updates it to version 1.30.');
  CopyPage.Add('CD image or SHOCK.EXE:', 'Terminator: Future Shock (*.ccd;*.img;*.iso;*.cue;*.bin;*.nrg;SHOCK.EXE)|*.ccd;*.img;*.iso;*.cue;*.bin;*.nrg;SHOCK.EXE|All files|*.*', '.ccd');
  CopyPage.Values[0] := ExpandConstant('{param:GAMECOPY|}');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if (CurPageID = CopyPage.ID) and not FileExists(CopyPage.Values[0]) then begin
    MsgBox('Please pick your Terminator: Future Shock CD image, or SHOCK.EXE on the disc or in a game folder.', mbError, MB_OK);
    Result := False;
  end;
end;

function ImportError(Code: Integer): String;
begin
  case Code of
    2: Result := 'That file could not be read as a CD image or folder.';
    3: Result := 'That is not the Terminator: Future Shock CD.';
    8, 9: Result := 'The 1.30 update could not be applied to these files.';
    10: Result := 'That game folder is not version 1.0 or 1.30.';
  else
    Result := 'The game could not be copied (error ' + IntToStr(Code) + ').';
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
  App: String;
begin
  if CurStep = ssPostInstall then begin
    App := ExpandConstant('{app}');
    Log('Game copy: [' + CopyPage.Values[0] + ']');
    WizardForm.StatusLabel.Caption := 'Copying the game from your CD and updating it to 1.30...';
    if not Exec(App + '\tfshock.exe', '--import "' + CopyPage.Values[0] + '" --patch "' + ExpandConstant('{tmp}\TFS130.EXE') + '"',
                App, SW_HIDE, ewWaitUntilTerminated, Code) then
      Code := -1;
    if Code <> 0 then
      SuppressibleMsgBox(ImportError(Code) + #13#10 + '(details in tfshock.log)' + #13#10 +
             'The game will ask for your copy again when it starts.', mbError, MB_OK, IDOK);
  end;
end;
