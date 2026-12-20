!ifndef OUTDIR
!define OUTDIR "..\build\client"
!endif

!ifndef VERSION
!define VERSION "1.0.0"
!endif

!ifndef EXEPATH
!define EXEPATH "build\client\klyro-client.exe"
!endif

!ifndef ASSETDIR
!define ASSETDIR "client\assets"
!endif

!include "MUI2.nsh"
!include "nsDialogs.nsh"
!include "LogicLib.nsh"
!include "WinMessages.nsh"

Name "Klyro Setup"
Caption "Klyro Setup"
OutFile "${OUTDIR}\Klyro-Setup.exe"
InstallDir "$LOCALAPPDATA\Klyro"
InstallDirRegKey HKCU "Software\Klyro" "InstallDir"
RequestExecutionLevel user
XPStyle on
BrandingText "KLYRO  /  DESKTOP SETUP"

SetCompressor /SOLID lzma
SetCompressorDictSize 16
SetDatablockOptimize on

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Klyro"
VIAddVersionKey "CompanyName" "Klyro"
VIAddVersionKey "FileDescription" "Klyro Desktop Client"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"

!define MUI_ABORTWARNING
!define MUI_BGCOLOR "F4F6FA"
!define MUI_TEXTCOLOR "14213A"
!define MUI_HEADER_TRANSPARENT_TEXT
!define MUI_FINISHPAGE_TITLE "Klyro is ready"
!define MUI_FINISHPAGE_TEXT "Klyro has been installed on this computer."
!define MUI_FINISHPAGE_RUN "$INSTDIR\klyro-client.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch Klyro"
!define MUI_UNCONFIRMPAGE_TEXT_TOP "Remove Klyro and its installed files from this computer?"

Var Dialog
Var BrandTitleFont
Var BrandBodyFont
Var WelcomeTitle
Var InstallPathInput
Var BrowseButton
Var DesktopShortcutCheck
Var CreateDesktopShortcut

Page custom WelcomePageCreate
Page custom InstallOptionsPageCreate InstallOptionsPageLeave
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Function .onInit
    CreateFont $BrandTitleFont "Segoe UI" 22 700
    CreateFont $BrandBodyFont "Segoe UI" 9 400
    StrCpy $CreateDesktopShortcut 1
FunctionEnd

Function WelcomePageCreate
    nsDialogs::Create 1018
    Pop $Dialog
    ${If} $Dialog == error
        Abort
    ${EndIf}

    SetCtlColors $Dialog "1B2435" "F4F6FA"

    ${NSD_CreateLabel} 0 0 36% 100% " "
    Pop $0
    SetCtlColors $0 "FFFFFF" "111A2C"

    ${NSD_CreateLabel} 7% 25% 27% 28u "KLYRO"
    Pop $0
    SetCtlColors $0 "FFFFFF" "111A2C"
    SendMessage $0 ${WM_SETFONT} $BrandTitleFont 1

    ${NSD_CreateLabel} 7% 49% 26% 18u "DESKTOP CLIENT"
    Pop $0
    SetCtlColors $0 "8EAFFF" "111A2C"
    SendMessage $0 ${WM_SETFONT} $BrandBodyFont 1

    ${NSD_CreateLabel} 43% 16% 53% 24u "WELCOME TO KLYRO"
    Pop $WelcomeTitle
    SetCtlColors $WelcomeTitle "14213A" "F4F6FA"
    SendMessage $WelcomeTitle ${WM_SETFONT} $BrandTitleFont 1

    ${NSD_CreateLabel} 43% 42% 52% 42u "Install the Klyro desktop client to bring your games, friends, and account together in one place."
    Pop $0
    SetCtlColors $0 "4C586B" "F4F6FA"
    SendMessage $0 ${WM_SETFONT} $BrandBodyFont 1

    ${NSD_CreateLabel} 43% 72% 52% 24u "Per-user install  /  No administrator access needed"
    Pop $0
    SetCtlColors $0 "60718A" "F4F6FA"
    SendMessage $0 ${WM_SETFONT} $BrandBodyFont 1

    nsDialogs::Show
FunctionEnd

Function InstallOptionsPageCreate
    nsDialogs::Create 1018
    Pop $Dialog
    ${If} $Dialog == error
        Abort
    ${EndIf}

    SetCtlColors $Dialog "1B2435" "F4F6FA"

    ${NSD_CreateLabel} 0 0 36% 100% " "
    Pop $0
    SetCtlColors $0 "FFFFFF" "111A2C"

    ${NSD_CreateLabel} 7% 25% 27% 28u "KLYRO"
    Pop $0
    SetCtlColors $0 "FFFFFF" "111A2C"
    SendMessage $0 ${WM_SETFONT} $BrandTitleFont 1

    ${NSD_CreateLabel} 7% 49% 26% 18u "YOUR SETUP"
    Pop $0
    SetCtlColors $0 "8EAFFF" "111A2C"
    SendMessage $0 ${WM_SETFONT} $BrandBodyFont 1

    ${NSD_CreateLabel} 43% 12% 53% 24u "CHOOSE YOUR SETUP"
    Pop $0
    SetCtlColors $0 "14213A" "F4F6FA"
    SendMessage $0 ${WM_SETFONT} $BrandTitleFont 1

    ${NSD_CreateLabel} 43% 34% 52% 16u "Install location"
    Pop $0
    SetCtlColors $0 "4C586B" "F4F6FA"
    SendMessage $0 ${WM_SETFONT} $BrandBodyFont 1

    ${NSD_CreateText} 43% 48% 39% 20u "$INSTDIR"
    Pop $InstallPathInput
    SetCtlColors $InstallPathInput "1B2435" "FFFFFF"

    ${NSD_CreateButton} 84% 48% 13% 20u "Browse"
    Pop $BrowseButton
    nsDialogs::OnClick $BrowseButton BrowseInstallFolder

    ${NSD_CreateCheckBox} 43% 65% 54% 18u "Create a desktop shortcut"
    Pop $DesktopShortcutCheck
    ${NSD_Check} $DesktopShortcutCheck
    SetCtlColors $DesktopShortcutCheck "1B2435" "F4F6FA"

    ${NSD_CreateLabel} 43% 82% 53% 18u "A Klyro shortcut will also be added to your Start Menu."
    Pop $0
    SetCtlColors $0 "60718A" "F4F6FA"
    SendMessage $0 ${WM_SETFONT} $BrandBodyFont 1

    nsDialogs::Show
FunctionEnd

Function BrowseInstallFolder
    nsDialogs::SelectFolderDialog "Choose the Klyro install folder" "$INSTDIR"
    Pop $R1
    StrCmp $R1 "error" BrowseInstallFolderDone
    ${NSD_SetText} $InstallPathInput $R1
BrowseInstallFolderDone:
FunctionEnd

Function InstallOptionsPageLeave
    ${NSD_GetText} $InstallPathInput $INSTDIR
    ${If} $INSTDIR == ""
        MessageBox MB_ICONEXCLAMATION "Choose an install location to continue."
        Abort
    ${EndIf}
    ${NSD_GetState} $DesktopShortcutCheck $CreateDesktopShortcut
FunctionEnd

Section "Klyro Desktop Client" SecMain
    SectionIn RO

    SetOutPath "$INSTDIR"
    File "${EXEPATH}"

    SetOutPath "$INSTDIR\assets"
    File /r "${ASSETDIR}\*.*"

    SetOutPath "$INSTDIR\source\UltimateAntiCheat"
    File /r "${OUTDIR}\source\UltimateAntiCheat\*.*"

    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    WriteRegStr HKCU "Software\Klyro" "InstallDir" "$INSTDIR"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "DisplayName" "Klyro"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "Publisher" "Klyro"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "DisplayIcon" "$INSTDIR\klyro-client.exe"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "UninstallString" "$INSTDIR\Uninstall.exe"
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "NoModify" 1
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "NoRepair" 1

    CreateDirectory "$SMPROGRAMS\Klyro"
    CreateShortCut "$SMPROGRAMS\Klyro\Klyro.lnk" "$INSTDIR\klyro-client.exe"
    CreateShortCut "$SMPROGRAMS\Klyro\Uninstall Klyro.lnk" "$INSTDIR\Uninstall.exe"
    ${If} $CreateDesktopShortcut == 1
        CreateShortCut "$DESKTOP\Klyro.lnk" "$INSTDIR\klyro-client.exe"
    ${EndIf}
SectionEnd

Section "Uninstall"
    Delete "$INSTDIR\klyro-client.exe"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir /r "$INSTDIR\assets"
    RMDir /r "$INSTDIR\source"
    RMDir "$INSTDIR"
    Delete "$APPDATA\Klyro\session.dat"
    RMDir "$APPDATA\Klyro"

    Delete "$SMPROGRAMS\Klyro\Klyro.lnk"
    Delete "$SMPROGRAMS\Klyro\Uninstall Klyro.lnk"
    RMDir "$SMPROGRAMS\Klyro"
    Delete "$DESKTOP\Klyro.lnk"

    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro"
    DeleteRegKey HKCU "Software\Klyro"
SectionEnd
