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
; 编译器默认把向导放大到 120% 并按 DPI 额外加宽，显式回到 100% 并关闭宽高比补偿，
; 安装与卸载窗口保持经典尺寸
WizardSizePercent=100,100
WizardKeepAspectRatio=no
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

[LangOptions]
; 编译器默认把界面字体改为 9 点 Segoe UI 并按字体放大整套版式，仅调百分比仍偏大；
; 显式恢复 8 点 Tahoma 与原始换算基准，安装与卸载窗口回到紧凑的经典尺寸
DialogFontName=Tahoma
DialogFontSize=8
DialogFontBaseScaleHeight=13
DialogFontBaseScaleWidth=6
WelcomeFontName=Verdana
WelcomeFontSize=12

[Tasks]
Name: "autostart"; Description: "开机时自动启动 Glasswing"; GroupDescription: "启动选项:"; Flags: checkedonce

[Files]
Source: "..\build\Release\{#AppExeName}"; DestDir: "{app}"; Flags: ignoreversion
; 应用按动态 CRT 构建，运行库随安装包一并部署到安装目录，目标机器无需预装
Source: "..\build\Release\msvcp140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\vcruntime140.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\Release\vcruntime140_1.dll"; DestDir: "{app}"; Flags: ignoreversion

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Glasswing"; ValueData: """{app}\{#AppExeName}"""; Flags: uninsdeletevalue; Tasks: autostart

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: nowait postinstall skipifsilent

[Code]
var
  WasRunning: Boolean;
  DeleteUserData: Boolean;
  RunValueOwned: Boolean;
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

function StartupApprovedKeyPath(): String;
begin
  // 任务管理器的「启动」页把启用与禁用记录单独保存在这里
  Result := 'Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run';
end;

function AppExePath(): String;
begin
  Result := ExpandConstant('{app}\{#AppExeName}');
end;

function IsAppRunning(): Boolean;
begin
  Result := FindWindowByClassName('GlasswingHost') <> 0;
end;

// 退出请求协议：0 没有同路径实例，1 已完整退出，2 超时仍有实例。
// 应用只关闭与自身可执行文件同路径的常驻实例，因此返回码可以准确
// 反映本安装是否已退出，不会被其他副本干扰。
function QuitRunningInstance(): Integer;
var
  ResultCode: Integer;
begin
  Result := 0;
  if not FileExists(AppExePath()) then
    Exit;
  if not Exec(AppExePath(), '--quit', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
  begin
    if IsAppRunning() then
      Result := 2;
    Exit;
  end;
  Result := ResultCode;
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

function InitializeUninstall: Boolean;
var
  Code: Integer;
begin
  Result := True;
  DeleteUserData := False;
  // 卸载器开始工作前先请常驻实例完整退出；关不掉就直接中止，
  // 避免带着被占用的可执行文件进入删除阶段，留下删不干净的安装
  Code := QuitRunningInstance();
  if Code = 2 then
  begin
    if not UninstallSilent then
      MsgBox('Glasswing 正在运行且未能自动退出，卸载已中止。' + #13#10 + #13#10 +
             '请手动退出 Glasswing 后重新运行卸载程序。', mbError, MB_OK);
    Result := False;
    Exit;
  end;
  // 进程退出后文件句柄释放有极短延迟，留出余量再进入删除阶段
  if Code = 1 then
    Sleep(300);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  RunValue: String;
  DataDir: String;
begin
  if CurUninstallStep = usUninstall then
  begin
    // 自启项归属在删除开始前判定：安装器登记的条目会先被卸载流程移除，
    // 这里保留判断结果供后续一并清理任务管理器里的启用记录
    RunValueOwned := RegQueryStringValue(HKCU, RunKeyPath(), 'Glasswing', RunValue) and
                     (CompareText(Trim(RemoveQuotes(RunValue)), AppExePath()) = 0);

    // 删除前先确认本地数据去留：交互式卸载询问，静默卸载保留数据
    if not UninstallSilent then
      DeleteUserData :=
        MsgBox('是否同时删除本地数据（截图、剪贴板历史、暂存列表与设置）？' + #13#10 + #13#10 +
               '选择「否」将保留这些数据，重新安装后可继续使用。',
               mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES;
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    // 只清理指向本安装目录的自启项，避免误删其他副本留下的设置
    if RunValueOwned or
       (RegQueryStringValue(HKCU, RunKeyPath(), 'Glasswing', RunValue) and
        (CompareText(Trim(RemoveQuotes(RunValue)), AppExePath()) = 0)) then
    begin
      RegDeleteValue(HKCU, RunKeyPath(), 'Glasswing');
      RegDeleteValue(HKCU, StartupApprovedKeyPath(), 'Glasswing');
    end;

    // 程序文件全部移除后再删数据：中途失败时用户数据不会受损
    if DeleteUserData then
    begin
      DataDir := ExpandConstant('{localappdata}\Glasswing');
      DelTree(DataDir, True, True, True);
      if DirExists(DataDir) and not UninstallSilent then
        MsgBox('部分本地数据未能删除，可在卸载完成后手动删除：' + #13#10 + DataDir,
               mbInformation, MB_OK);
    end;
  end;
end;
