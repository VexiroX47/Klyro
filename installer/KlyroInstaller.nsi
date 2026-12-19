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

Name "Klyro"
OutFile "${OUTDIR}\Klyro-Setup.exe"
InstallDir "$LOCALAPPDATA\Klyro"
InstallDirRegKey HKCU "Software\Klyro" "InstallDir"
RequestExecutionLevel user

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Klyro"
VIAddVersionKey "CompanyName" "Klyro"
VIAddVersionKey "FileDescription" "Klyro Desktop Client"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Welcome to Klyro"
!define MUI_WELCOMEPAGE_TEXT "Klyro will be installed on this computer.$\r$\n$\r$\nThis installer also adds Start Menu and desktop shortcuts."
!define MUI_FINISHPAGE_TITLE "Klyro is ready"
!define MUI_FINISHPAGE_TEXT "Klyro was installed successfully."
!define MUI_FINISHPAGE_RUN "$INSTDIR\klyro-client.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch Klyro"
!define MUI_UNCONFIRM "Remove Klyro and all of its installed files?"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Section "Klyro Desktop Client" SecMain
    SectionIn RO

    SetOutPath "$INSTDIR"
    File "${EXEPATH}"

    SetOutPath "$INSTDIR\assets"
    File /r "${ASSETDIR}\*.*"

    SetOutPath "$INSTDIR"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    WriteRegStr HKCU "Software\Klyro" "InstallDir" "$INSTDIR"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "DisplayName" "Klyro"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "DisplayVersion" "${VERSION}"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "Publisher" "Klyro"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "UninstallString" "$INSTDIR\Uninstall.exe"
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "NoModify" 1
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro" "NoRepair" 1

    CreateDirectory "$SMPROGRAMS\Klyro"
    CreateShortCut "$SMPROGRAMS\Klyro\Klyro.lnk" "$INSTDIR\klyro-client.exe"
    CreateShortCut "$SMPROGRAMS\Klyro\Uninstall Klyro.lnk" "$INSTDIR\Uninstall.exe"
    CreateShortCut "$DESKTOP\Klyro.lnk" "$INSTDIR\klyro-client.exe"
SectionEnd

Section "Uninstall"
    Delete "$INSTDIR\klyro-client.exe"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir /r "$INSTDIR\assets"
    RMDir "$INSTDIR"

    Delete "$SMPROGRAMS\Klyro\Klyro.lnk"
    Delete "$SMPROGRAMS\Klyro\Uninstall Klyro.lnk"
    RMDir "$SMPROGRAMS\Klyro"
    Delete "$DESKTOP\Klyro.lnk"

    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\Klyro"
    DeleteRegKey HKCU "Software\Klyro"
SectionEnd
