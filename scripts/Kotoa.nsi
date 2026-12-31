; SPDX-License-Identifier: AGPL-3.0-only
Unicode true
RequestExecutionLevel user
ManifestDPIAware true
ManifestSupportedOS all
SetCompressor /SOLID lzma
CRCCheck force
Name "Kotoa ${VERSION}"
OutFile "${OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\Kotoa"
!define ARP "Software\Microsoft\Windows\CurrentVersion\Uninstall\Kotoa"
InstallDirRegKey HKCU "${ARP}" "InstallLocation"
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Kotoa"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "Kotoa Setup (Windows x64)"
VIAddVersionKey "LegalCopyright" "Kotoa contributors - AGPL-3.0-only"

!include "MUI2.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "WordFunc.nsh"
!define MUI_ICON "..\native\Kotoa.ico"
!define MUI_UNICON "..\native\Kotoa.ico"
!define MUI_ABORTWARNING
!define MUI_PAGE_CUSTOMFUNCTION_SHOW ShowDestination
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE CheckDestination
!define MUI_DIRECTORYPAGE_TEXT_TOP "$(Destination)"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "Japanese"

Var PreviousDir
Var PreviousVersion
!macro Text key en zh ja
    LangString ${key} ${LANG_ENGLISH} "${en}"
    LangString ${key} ${LANG_SIMPCHINESE} "${zh}"
    LangString ${key} ${LANG_JAPANESE} "${ja}"
!macroend
!insertmacro Text Destination \
    "Choose an empty folder for this user. Kotoa requires Microsoft Edge WebView2 Runtime. Audio drivers and plug-ins are not installed automatically." \
    "请选择当前用户可写的空文件夹。运行 Kotoa 需要 Microsoft Edge WebView2 Runtime。安装程序不会自动安装音频驱动或插件。" \
    "このユーザーが書き込める空のフォルダーを選択してください。Microsoft Edge WebView2 Runtime が必要です。オーディオドライバーやプラグインは自動でインストールされません。"
!insertmacro Text Update \
    "Update or repair Kotoa $PreviousVersion in this folder. Scenes and settings are preserved. To change folders, uninstall Kotoa first." \
    "将在原目录升级或修复 Kotoa $PreviousVersion，保留场景和设置。如需更换目录，请先卸载 Kotoa。" \
    "このフォルダーの Kotoa $PreviousVersion を更新または修復します。シーンと設定は保持されます。場所を変更するには、先にアンインストールしてください。"
!insertmacro Text Platform \
    "Kotoa requires 64-bit Windows 10 or later." \
    "Kotoa 需要 64 位 Windows 10 或更高版本。" \
    "Kotoa には 64 ビット版 Windows 10 以降が必要です。"
!insertmacro Text Newer \
    "A newer version of Kotoa is already installed." \
    "已安装更新版本的 Kotoa。" \
    "新しいバージョンの Kotoa が既にインストールされています。"
!insertmacro Text InvalidFolder \
    "Choose an empty folder or update the existing installation in place." \
    "请选择空目录，或在原安装目录升级。" \
    "空のフォルダーを選択するか、既存の場所で更新してください。"
!insertmacro Text FileError \
    "Cannot update files in $INSTDIR. Close Kotoa and check folder permissions, then retry." \
    "无法修改 $INSTDIR 中的文件。请退出 Kotoa，检查目录权限后重试。" \
    "$INSTDIR のファイルを変更できません。Kotoa を終了し、フォルダーのアクセス許可を確認して再試行してください。"

!macro Fail message
    MessageBox MB_OK|MB_ICONSTOP "$(${message})" /SD IDOK
    SetErrorLevel 1
    Abort
!macroend

Function .onInit
    SetShellVarContext current
    ${IfNot} ${RunningX64}
    ${OrIfNot} ${AtLeastWin10}
        !insertmacro Fail Platform
    ${EndIf}
    ReadRegStr $PreviousDir HKCU "${ARP}" "InstallLocation"
    ReadRegStr $PreviousVersion HKCU "${ARP}" "DisplayVersion"
    ${If} $PreviousDir != ""
        ${VersionCompare} "$PreviousVersion" "${VERSION}" $0
        ${If} $0 == 1
            !insertmacro Fail Newer
        ${EndIf}
    ${EndIf}
FunctionEnd

Function ShowDestination
    ${If} $PreviousDir != ""
        ${NSD_SetText} $mui.DirectoryPage.Text "$(Update)"
        EnableWindow $mui.DirectoryPage.Directory 0
        EnableWindow $mui.DirectoryPage.BrowseButton 0
    ${EndIf}
FunctionEnd

Function CheckDestination
    ${If} $PreviousDir != ""
        ${If} $INSTDIR != $PreviousDir
            !insertmacro Fail InvalidFolder
        ${EndIf}
    ${ElseIf} ${FileExists} "$INSTDIR\*.*"
        FindFirst $0 $1 "$INSTDIR\*.*"
        ${While} $1 != ""
            ${If} $1 != "."
            ${AndIf} $1 != ".."
                FindClose $0
                !insertmacro Fail InvalidFolder
            ${EndIf}
            FindNext $0 $1
        ${EndWhile}
        FindClose $0
    ${EndIf}
    SetErrorLevel 0
FunctionEnd

; Check the actual target executable, including when Kotoa is minimized.
!macro CheckWritable relative
    ${If} ${FileExists} "$INSTDIR\${relative}"
        System::Call 'kernel32::CreateFileW(w "$INSTDIR\${relative}", i 0x40000000, i 0, p 0, i 3, i 0, p 0) p.r0'
        ${If} $0 == -1
            !insertmacro Fail FileError
        ${EndIf}
        System::Call 'kernel32::CloseHandle(p r0)'
    ${EndIf}
!macroend

Section "Kotoa"
    Call CheckDestination
    !insertmacro CheckWritable "Kotoa.exe"
    !insertmacro CheckWritable "Uninstall.exe"
    ; The previous uninstaller knows exactly which files (including old Vite
    ; hashes) belonged to that build. Preserve registration until replaced.
    ${If} $PreviousDir != ""
    ${AndIf} ${FileExists} "$INSTDIR\Uninstall.exe"
        ClearErrors
        ExecWait '"$INSTDIR\Uninstall.exe" /S /UPDATE _?=$INSTDIR' $0
        ${If} ${Errors}
        ${OrIf} $0 != 0
            !insertmacro Fail FileError
        ${EndIf}
    ${EndIf}

    ClearErrors
    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    AllowSkipFiles off
    File /r "${PAYLOAD}\Kotoa\*"
    CreateShortcut "$SMPROGRAMS\Kotoa.lnk" "$INSTDIR\Kotoa.exe"
    WriteRegStr HKCU "${ARP}" "DisplayName" "Kotoa"
    WriteRegStr HKCU "${ARP}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "${ARP}" "Publisher" "Kotoa contributors"
    WriteRegStr HKCU "${ARP}" "DisplayIcon" '"$INSTDIR\Kotoa.exe",0'
    WriteRegStr HKCU "${ARP}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${ARP}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${ARP}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegStr HKCU "${ARP}" "URLInfoAbout" "https://github.com/zyzsdy/kotoa"
    WriteRegDWORD HKCU "${ARP}" "EstimatedSize" ${SIZE_KB}
    WriteRegDWORD HKCU "${ARP}" "NoModify" 1
    WriteRegDWORD HKCU "${ARP}" "NoRepair" 1
    ${If} ${Errors}
        !insertmacro Fail FileError
    ${EndIf}
SectionEnd

!include "FileFunc.nsh"
Section "Uninstall"
    SetShellVarContext current
    ReadRegStr $0 HKCU "${ARP}" "InstallLocation"
    ${If} $0 != $INSTDIR
        !insertmacro Fail InvalidFolder
    ${EndIf}
    SetOutPath "$TEMP"
    ClearErrors
    !include "${PAYLOAD}\remove.nsh"
    ${un.GetParameters} $0
    ClearErrors
    ${un.GetOptions} $0 "/UPDATE" $1
    ${If} ${Errors}
        ClearErrors
        Delete "$SMPROGRAMS\Kotoa.lnk"
        Delete "$INSTDIR\Uninstall.exe"
        DeleteRegKey HKCU "${ARP}"
        IfErrors DeleteFailed
        RMDir "$INSTDIR"
    ${EndIf}
    SetErrorLevel 0
    Goto Done
DeleteFailed:
    !insertmacro Fail FileError
Done:
SectionEnd
