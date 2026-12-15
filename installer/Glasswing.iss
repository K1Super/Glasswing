#define AppName "Glasswing"
#define AppExeName "Glasswing.exe"
; 版本号由构建脚本从 CMake 项目版本传入，脚本内不保存副本
#ifndef AppVersion
  #error AppVersion is not defined; pass /DAppVersion=<version> to ISCC
#endif

[Setup]
AppId={{8F3C1A62-5D7E-4B90-A2C4-7E19B3D05F28}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Glasswing
DefaultDirName={localappdata}\Programs\Glasswing
DisableDirPage=no
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=Glasswing-Setup
SetupIconFile=..\resources\glasswing.ico
UninstallDisplayIcon={app}\{#AppExeName}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=classic
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
UsePreviousAppDir=yes
SetupLogging=yes
CloseApplications=no
RestartApplications=no
VersionInfoVersion={#AppVersion}.0

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"

[Tasks]
Name: "autostart"; Description: "开机时自动启动 Glasswing"; GroupDescription: "启动选项:"; Flags: checkedonce

[Files]
Source: "..\build\Release\{#AppExeName}"; DestDir: "{app}"; Flags: ignoreversion
; 应用按动态 CRT 构建，运行库随安装包一并部署到安装目录，目标机器无需预装
Source: "..\build\Release\msvcp140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\vcruntime140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\vcruntime140_1.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Glasswing"; ValueData: """{app}\{#AppExeName}"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
var
  WasRunning: Boolean;
  InstallTypePage: TInputOptionWizardPage;

procedure InitializeWizard();
begin
  // 自定义安装页：标准安装直达默认目录，自定义安装展示目录页自行指定位置
  InstallTypePage := CreateInputOptionPage(wpWelcome,
    '安装方式', '选择安装方式',
    '标准安装使用默认目录并开启开机自启；自定义安装可以指定安装目录，并自行决定是否开机启动。',
    True, False);
  InstallTypePage.Add('标准安装（推荐）');
  InstallTypePage.Add('自定义安装');
  InstallTypePage.Values[0] := True;
end;

function IsCustomInstall(): Boolean;
begin
  Result := (InstallTypePage <> nil) and InstallTypePage.Values[1];
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  // 标准安装彻底回到默认目录：升级安装残留的旧路径不会带入本次安装
  if (InstallTypePage <> nil) and (CurPageID = InstallTypePage.ID) and
     not IsCustomInstall() then
    WizardForm.DirEdit.Text := ExpandConstant('{localappdata}\Programs\Glasswing');
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  // 标准安装不打扰目录选择；自定义安装展示目录页供用户指定位置
  Result := (PageID = wpSelectDir) and not IsCustomInstall();
end;

function RunKeyPath(): String;
begin
  Result := 'Software\Microsoft\Windows\CurrentVersion\Run';
end;

function AppExePath(): String;
begin
  Result := ExpandConstant('{app}\{#AppExeName}');
end;

function IsAppRunning(): Boolean;
begin
  Result := FindWindowByClassName('GlasswingHost') <> 0;
end;

procedure QuitRunningInstance();
var
  ResultCode: Integer;
begin
  if FileExists(AppExePath()) then
    Exec(AppExePath(), '--quit', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;

procedure WaitForInstanceExit();
var
  Attempt: Integer;
begin
  // 退出由窗口消息异步完成，必须等进程真正释放文件后再覆盖或删除。
  for Attempt := 1 to 60 do
  begin
    if not IsAppRunning() then
      Exit;
    Sleep(100);
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  NeedsRestart := False;
  // 运行中的常驻实例会占用可执行文件，安装前先请它完整关闭
  WasRunning := IsAppRunning();
  QuitRunningInstance();
  WaitForInstanceExit();
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  RunValue: String;
  ResultCode: Integer;
begin
  if CurStep = ssPostInstall then
  begin
    // 用户此前开启过开机自启时，把注册表路径迁移到安装目录，保持原有意图
    if RegQueryStringValue(HKCU, RunKeyPath(), 'Glasswing', RunValue) then
      RegWriteStringValue(HKCU, RunKeyPath(), 'Glasswing', '"' + AppExePath() + '"');

    // 交互式安装在完成页默认启动应用；静默升级不显示完成页，只在原本运行时恢复
    if WasRunning and WizardSilent then
      Exec(AppExePath(), '', '', SW_SHOWNORMAL, ewNoWait, ResultCode);
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  RunValue: String;
  ResultCode: Integer;
begin
  if CurUninstallStep = usUninstall then
  begin
    if FileExists(AppExePath()) then
      Exec(AppExePath(), '--quit', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
    WaitForInstanceExit();
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    // 只清理指向本安装目录的自启项，避免误删其他副本留下的设置
    if RegQueryStringValue(HKCU, RunKeyPath(), 'Glasswing', RunValue) and
       (CompareText(RemoveQuotes(RunValue), AppExePath()) = 0) then
      RegDeleteValue(HKCU, RunKeyPath(), 'Glasswing');

    if not UninstallSilent then
    begin
      if MsgBox('是否同时删除本地数据（截图、剪贴板历史、暂存文件与设置）？',
                mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
        DelTree(ExpandConstant('{localappdata}\Glasswing'), True, True, True);
    end;
  end;
end;
