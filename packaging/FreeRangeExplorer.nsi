Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"
SetCompressor /SOLID lzma

!ifndef STAGE
    !error "Set STAGE to the CMake installation directory."
!endif
!ifndef VERSION
    !error "Set VERSION to the contents of version.txt."
!endif
!ifndef OUTPUT
    !error "Set OUTPUT to the full installer path."
!endif

!define PRODUCT "FreeRange Explorer"
!define EXE "FreeRangeExplorer.exe"
!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PerlStudioFreeRangeExplorer"

Name "${PRODUCT}"
OutFile "${OUTPUT}"
InstallDir "$PROGRAMFILES64\Perl Studio\${PRODUCT}"
RequestExecutionLevel admin
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "CompanyName" "Perl Studio"
VIAddVersionKey "LegalCopyright" "Perl Studio"
VIAddVersionKey "FileDescription" "${PRODUCT} Setup"
VIAddVersionKey "FileVersion" "${VERSION}"

!define MUI_ICON "${__FILEDIR__}\..\desktop\explorer.ico"
!define MUI_UNICON "${__FILEDIR__}\..\desktop\explorer.ico"

!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_ICONSTOP "This installer requires 64-bit Windows."
        Abort
    ${EndIf}
    SetRegView 64
    ReadRegStr $0 HKLM "${KEY}" "InstallLocation"
    StrCmp $0 "" +2
    StrCpy $INSTDIR $0
FunctionEnd

Section "FreeRange Explorer"
    SetRegView 64
    SetShellVarContext all
    SetOutPath "$INSTDIR"
    File /r "${STAGE}\*"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    CreateDirectory "$SMPROGRAMS\Perl Studio"
    CreateShortCut "$SMPROGRAMS\Perl Studio\${PRODUCT}.lnk" "$INSTDIR\${EXE}"
    WriteRegStr HKLM "${KEY}" "DisplayName" "${PRODUCT}"
    WriteRegStr HKLM "${KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKLM "${KEY}" "Publisher" "Perl Studio"
    WriteRegStr HKLM "${KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${KEY}" "DisplayIcon" "$INSTDIR\${EXE}"
    WriteRegStr HKLM "${KEY}" "UninstallString" '$\"$INSTDIR\Uninstall.exe$\"'
    WriteRegDWORD HKLM "${KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
    SetRegView 64
    SetShellVarContext all
    Delete "$SMPROGRAMS\Perl Studio\${PRODUCT}.lnk"
    RMDir "$SMPROGRAMS\Perl Studio"
    !include "${REMOVE_LIST}"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
    DeleteRegKey HKLM "${KEY}"
SectionEnd
