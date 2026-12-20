; TV MODE: MPC-HC TV's own place next to a plain MPC-HC (included from mpc-hc_setup.iss, [Code] section).
;
; Up to 0.3.1 MPC-HC TV used MPC-HC's installer ID and folder, so each replaced the other. It has its own now. An
; MPC-HC TV installed under MPC-HC's ID is moved: its files next to the player (ini, shaders, toolbars), the choices
; made in its installer and its file types come along, then its own uninstaller removes it. A plain MPC-HC under
; that ID (no " TV " in its name in Windows' app list) is never touched.

; where Windows keeps the app list and the file types
#ifndef uninst_root
  #define uninst_root   "HKLM"
#endif
#ifndef classes_root
  #define classes_root  "HKCR"
  #define classes_key   ""
#endif
#define uninst_key      "SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\"

#ifdef x64Build
  #define shared_progid "mplayerc64"
  #define own_progid    "mpchctv64"
  #define shared_clsid1 "{97A8DFA8-4C28-4F94-B4B0-5E2EE02653FF}"
  #define shared_clsid2 "{7FDF201D-C5E2-4A23-9A0C-D74E895286CB}"
  #define own_clsid1    "{DBA4334D-496F-4743-857D-17F137529AF1}"
  #define own_clsid2    "{9C0B2532-BCD4-4518-BA2D-601B355DD2B7}"
  #define own_app_name  "MPC-HC TV"
#else
  #define shared_progid "mplayerc"
  #define own_progid    "mpchctv32"
  #define shared_clsid1 "{350FCB02-242B-4716-8E0F-D7B7DCF28EA8}"
  #define shared_clsid2 "{A1A14499-02C8-4A17-8895-927251C821B2}"
  #define own_clsid1    "{D37A66F7-1EBA-4957-B14D-D0FB345E3163}"
  #define own_clsid2    "{117F76F3-E0E1-4DD3-B058-085ABB8C072D}"
  #define own_app_name  "MPC-HC TV (32-bit)"
#endif

[Code]
var
  OldRead, OldIsTv, OldTasksTaken: Boolean;
  OldDir, OldUninstaller, OldTasks, OldTasksOff: String;

// The MPC-HC TV installed under MPC-HC's ID, if any
function OldTvInstalled(): Boolean;
var
  Key, Name: String;
begin
  if not OldRead then begin
    OldRead := True;
    Key := '{#uninst_key}{#mpchc_app_id}_is1';
    if RegQueryStringValue({#uninst_root}, Key, 'DisplayName', Name) and (Pos(' TV ', Name) > 0) and
       RegQueryStringValue({#uninst_root}, Key, 'InstallLocation', OldDir) and
       RegQueryStringValue({#uninst_root}, Key, 'UninstallString', OldUninstaller) then begin
      OldDir := RemoveBackslashUnlessRoot(OldDir);
      OldUninstaller := RemoveQuotes(OldUninstaller);
      OldIsTv := (OldDir <> '') and FileExists(OldUninstaller);
      RegQueryStringValue({#uninst_root}, Key, 'Inno Setup: Selected Tasks', OldTasks);
      RegQueryStringValue({#uninst_root}, Key, 'Inno Setup: Deselected Tasks', OldTasksOff);
    end;
  end;
  Result := OldIsTv;
end;

// Its settings, when they are in a file next to the player
function OldTvSettingsFile(): Boolean;
begin
  Result := OldTvInstalled() and FileExists(OldDir + '\{#mpchc_ini}');
end;

function IsPlainMpcHc(Root: Integer; Id: String): Boolean;
var
  Name: String;
begin
  Result := RegQueryStringValue(Root, '{#uninst_key}' + Id + '_is1', 'DisplayName', Name) and (Pos(' TV ', Name) = 0);
end;

// Added to the uninstaller's question about the settings, which both players share
function SharedSettingsNote(): String;
begin
  Result := '';
  if IsPlainMpcHc(HKLM32, '{#mpchc_app_id_x86}') or (IsWin64 and IsPlainMpcHc(HKLM64, '{#mpchc_app_id_x64}')) then
    Result := #13#10#13#10 + 'MPC-HC is installed too and uses the same settings: deleting them resets it as well.';
end;

function TvInstallFolder(): String;
begin
  Result := ExpandConstant('{pf}\{#display_name}');
  // a folder picked by hand stays; MPC-HC's own is left to MPC-HC
  if OldTvInstalled() and DirExists(OldDir) and (CompareText(OldDir, ExpandConstant('{pf}\{#app_name}')) <> 0) then
    Result := OldDir;
end;

procedure CopyFiles(FromDir, ToDir, Mask: String; SubDirs: Boolean);
var
  Rec: TFindRec;
begin
  if FindFirst(AddBackslash(FromDir) + Mask, Rec) then begin
    try
      repeat
        if Rec.Attributes and FILE_ATTRIBUTE_DIRECTORY = 0 then begin
          if ForceDirectories(ToDir) then
            CopyFile(AddBackslash(FromDir) + Rec.Name, AddBackslash(ToDir) + Rec.Name, False);
        end
        else if SubDirs and (Rec.Name <> '.') and (Rec.Name <> '..') then
          CopyFiles(AddBackslash(FromDir) + Rec.Name, AddBackslash(ToDir) + Rec.Name, '*', True);
      until not FindNext(Rec);
    finally
      FindClose(Rec);
    end;
  end;
end;

// What belongs to the user next to the player
procedure CopyUserFiles(FromDir, ToDir: String);
begin
  CopyFiles(FromDir, ToDir, '{#mpchc_name}*.ini', False);
  CopyFiles(FromDir, ToDir, '*.mpcpl', False);
  CopyFiles(FromDir + '\Shaders', ToDir + '\Shaders', '*', True);
  CopyFiles(FromDir + '\Shaders11', ToDir + '\Shaders11', '*', True);
  CopyFiles(FromDir + '\Toolbars', ToDir + '\Toolbars', '*', True);
end;

function ReplacePath(Value, OldPath, NewPath: String): String;
var
  At: Integer;
begin
  Result := '';
  At := Pos(Lowercase(OldPath), Lowercase(Value));
  while At > 0 do begin
    Result := Result + Copy(Value, 1, At - 1) + NewPath;
    Delete(Value, 1, At + Length(OldPath) - 1);
    At := Pos(Lowercase(OldPath), Lowercase(Value));
  end;
  Result := Result + Value;
end;

// Points every text value below Key that names the old folder at the new one
procedure MoveKey(Root: Integer; Key, OldPath, NewPath: String);
var
  Names: TArrayOfString;
  Value, Moved: String;
  I: Integer;
begin
  if RegGetValueNames(Root, Key, Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
      if RegQueryStringValue(Root, Key, Names[I], Value) then begin
        Moved := ReplacePath(Value, OldPath, NewPath);
        if Moved <> Value then
          RegWriteStringValue(Root, Key, Names[I], Moved);
      end;
  if RegGetSubkeyNames(Root, Key, Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
      MoveKey(Root, Key + '\' + Names[I], OldPath, NewPath);
end;

// The file types, AutoPlay and folder entries of the old place open the player in the new one, so a default program
// chosen in Windows stays. Entries of another player are left alone: only values that name the old folder change.
procedure MoveFileTypes(NewDir: String);
var
  Names: TArrayOfString;
  OldPath, NewPath, Name, Command: String;
  I: Integer;
begin
  OldPath := AddBackslash(OldDir);
  NewPath := AddBackslash(NewDir);
  if RegGetSubkeyNames({#classes_root}, '{#classes_key}', Names) then
    for I := 0 to GetArrayLength(Names) - 1 do begin
      Name := Lowercase(Names[I]);
      if (Pos('{#shared_progid}.', Name) = 1) and
         RegQueryStringValue({#classes_root}, '{#classes_key}' + Names[I] + '\shell\open\command', '', Command) and
         (Pos(Lowercase(OldPath), Lowercase(Command)) > 0) then begin
        // MPC-HC's drop classes, which this player doesn't serve: Windows uses the command line instead
        RegDeleteKeyIncludingSubkeys({#classes_root}, '{#classes_key}' + Names[I] + '\shell\open\DropTarget');
        RegDeleteKeyIncludingSubkeys({#classes_root}, '{#classes_key}' + Names[I] + '\shell\enqueue\DropTarget');
      end;
      if (Pos('{#shared_progid}.', Name) = 1) or (Pos('{#own_progid}.', Name) = 1) then
        MoveKey({#classes_root}, '{#classes_key}' + Names[I], OldPath, NewPath);
    end;
  if RegGetSubkeyNames({#classes_root}, '{#classes_key}Directory\shell', Names) then
    for I := 0 to GetArrayLength(Names) - 1 do begin
      Name := Lowercase(Names[I]);
      if (Pos('{#shared_progid}.', Name) = 1) or (Pos('{#own_progid}.', Name) = 1) then
        MoveKey({#classes_root}, '{#classes_key}Directory\shell\' + Names[I], OldPath, NewPath);
    end;
  MoveKey({#classes_root}, '{#classes_key}CLSID\{#own_clsid1}', OldPath, NewPath);
  MoveKey({#classes_root}, '{#classes_key}CLSID\{#own_clsid2}', OldPath, NewPath);
  MoveKey({#classes_root}, '{#classes_key}CLSID\{#shared_clsid1}', OldPath, NewPath);
  MoveKey({#classes_root}, '{#classes_key}CLSID\{#shared_clsid2}', OldPath, NewPath);
  MoveKey({#classes_root}, '{#classes_key}Applications\{#mpchc_exe}', OldPath, NewPath);
  MoveKey({#uninst_root}, 'SOFTWARE\Clients\Media\{#own_app_name}', OldPath, NewPath);
  MoveKey({#uninst_root}, 'SOFTWARE\Clients\Media\Media Player Classic', OldPath, NewPath);
  MoveKey({#uninst_root}, 'SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\AutoplayHandlers\Handlers', OldPath, NewPath);
end;

procedure RemoveOldTv();
var
  NewDir, Keep: String;
  ResultCode, I: Integer;
begin
  NewDir := RemoveBackslashUnlessRoot(ExpandConstant('{app}'));
  Keep := ExpandConstant('{tmp}\keep');
  // first a copy: the old uninstaller also removes the shaders and toolbars it installed, edited or not
  CopyUserFiles(OldDir, Keep);
  if not Exec(OldUninstaller, '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Log('The old uninstaller did not start: ' + SysErrorMessage(ResultCode));
  I := 0;
  while FileExists(OldUninstaller) and (I < 50) do begin // it deletes itself just after it ends
    Sleep(200);
    I := I + 1;
  end;
  CopyUserFiles(Keep, NewDir);
  if CompareText(OldDir, NewDir) <> 0 then begin
    // a settings file left behind would be used by a plain MPC-HC installed there later
    if FileExists(NewDir + '\{#mpchc_ini}') then
      DeleteFile(OldDir + '\{#mpchc_ini}');
    MoveFileTypes(NewDir);
  end;
end;

<event('CurStepChanged')>
procedure TvStepChanged(CurStep: TSetupStep);
begin
  if (CurStep = ssInstall) and OldTvInstalled() then
    RemoveOldTv();
end;

<event('RegisterExtraCloseApplicationsResources')>
procedure TvCloseApplications();
begin
  if OldTvInstalled() then
    RegisterExtraCloseApplicationsResource(False, OldDir + '\{#mpchc_exe}');
end;

// The folder page says what happens to the installed version
<event('InitializeWizard')>
procedure TvInitializeWizard();
var
  Note: TNewStaticText;
begin
  if OldTvInstalled() then begin
    Note := TNewStaticText.Create(WizardForm);
    Note.Parent := WizardForm.SelectDirPage;
    Note.Top := WizardForm.DirEdit.Top + WizardForm.DirEdit.Height + ScaleY(16);
    Note.Width := WizardForm.SelectDirPage.ClientWidth;
    Note.AutoSize := False; // its own sizing counts the lines before they wrap
    Note.Height := WizardForm.DiskSpaceLabel.Top - Note.Top - ScaleY(8);
    Note.WordWrap := True;
    Note.Caption := 'MPC-HC TV now has its own folder, so a plain MPC-HC can be installed next to it. The version in' + #13#10 +
      OldDir + #13#10 + 'is moved here, with its settings file, shaders and file types.' + #13#10#13#10 +
      'If another app starts the player (Emby, Jellyfin, Plex, Kodi ...), change the path there to this folder, or choose the old folder above to keep the path.';
  end;
end;

function AddChoice(List, Item: String; Ticked: Boolean): String;
begin
  Result := List;
  if Result <> '' then
    Result := Result + ',';
  if not Ticked then
    Result := Result + '!';
  Result := Result + Item;
end;

// The boxes start as they were left the last time (the installer remembers them by its ID, which is new). Not the two
// that act once: reset settings and video files.
<event('CurPageChanged')>
procedure TvPageChanged(CurPageID: Integer);
var
  List, Item, Choice: String;
  At, Pass: Integer;
begin
  if (CurPageID <> wpSelectTasks) or OldTasksTaken or not OldTvInstalled() then
    Exit;
  OldTasksTaken := True;
  if (ExpandConstant('{param:TASKS|-}') <> '-') or (ExpandConstant('{param:MERGETASKS|-}') <> '-') then
    Exit;
  Choice := '';
  for Pass := 0 to 1 do begin
    if Pass = 0 then
      List := OldTasksOff + ','
    else
      List := OldTasks + ',';
    At := Pos(',', List);
    while At > 0 do begin
      Item := Trim(Copy(List, 1, At - 1));
      Delete(List, 1, At);
      if (Item <> '') and (Item <> 'reset_settings') and (Item <> 'videofiles') then begin
        // one box with two labels (new install / existing settings)
        if Item = 'tv_recommended' then
          Item := 'tv_recommended_existing'
        else if Item = 'tv_recommended_existing' then
          Choice := AddChoice(Choice, 'tv_recommended', Pass = 1);
        Choice := AddChoice(Choice, Item, Pass = 1);
      end;
      At := Pos(',', List);
    end;
  end;
  if Choice <> '' then
    WizardSelectTasks(Choice);
end;

// The file types go with the player, also when the settings are kept (the player removes only its own)
<event('CurUninstallStepChanged')>
procedure TvUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  ResultCode: Integer;
begin
  if CurUninstallStep = usUninstall then
    Exec(ExpandConstant('{app}\{#mpchc_exe}'), '/unregall', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;
