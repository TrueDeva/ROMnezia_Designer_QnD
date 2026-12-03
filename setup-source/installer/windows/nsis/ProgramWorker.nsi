; Copyright (C) ROMnezia contributors. SPDX-License-Identifier: AGPL-3.0-only
Unicode true
SetCompressor zlib
CRCCheck force
RequestExecutionLevel admin
ManifestSupportedOS Win10
SilentInstall silent
Name "ROMnézia QnD Program Setup"
OutFile "${QND_OUT}"
VIProductVersion "${QND_VERSION}.0"
VIAddVersionKey "ProductName" "ROMnézia QnD"
VIAddVersionKey "FileDescription" "ROMnézia QnD program installation"
VIAddVersionKey "CompanyName" "Gehenna Audio"
VIAddVersionKey "FileVersion" "${QND_VERSION}.0"
VIAddVersionKey "ProductVersion" "${QND_VERSION}"
VIAddVersionKey "LegalCopyright" "Copyright © ROMnézia contributors"
ShowUninstDetails nevershow

!include LogicLib.nsh
!include x64.nsh
!include FileFunc.nsh
!include WordFunc.nsh
!include StrFunc.nsh
${StrStr}
${StrRep}
${StrCase}
!include "${QND_LEGACY_PINS}"

!define APP_NAME "ROMneziaDesignerQnD.exe"
!define BUNDLE_NAME "ROMneziaDesignerQnD.vst3"
!define BINARY "Contents\x86_64-win\${BUNDLE_NAME}"
!define MODULE "Contents\Resources\moduleinfo.json"
!define ARP "Software\Microsoft\Windows\CurrentVersion\Uninstall\ROMneziaDesignerQnD"
!define SHORTCUT "ROMnezia QnD.lnk"

Var AppDir
Var BundleDir
Var AppNext
Var BundleNext
Var AppOld
Var BundleOld
Var RecoveryDir
Var PriorProduct
Var RecoveryPath
Var RecoveryCreated
Var ExpectedHash
Var PriorVersion
Var PriorFeatures
Var MsiResult
Var LegacyRemoved
Var MovedOldApp
Var MovedOldBundle
Var MovedNewApp
Var MovedNewBundle
Var WroteShortcut
Var FailureCode
Var Mutex
Var BootId

!macro SafePath path fail
    System::Call 'kernel32::GetFileAttributesW(w "${path}") i.r0'
    ${If} $0 != -1
        IntOp $0 $0 & 0x400
        ${If} $0 != 0
            Goto ${fail}
        ${EndIf}
    ${EndIf}
!macroend

!macro ProgramUnlocked path fail
    ${If} ${FileExists} "${path}"
        System::Call 'kernel32::CreateFileW(w "${path}", i 0x40000000, i 0, p 0, i 3, i 0x02000000, p 0) p.r0'
        ${If} $0 == -1
            Goto ${fail}
        ${EndIf}
        System::Call 'kernel32::CloseHandle(p r0)'
    ${EndIf}
!macroend

!macro SetMachinePaths
    SetRegView 64
    SetShellVarContext all
    StrCpy $AppDir "$PROGRAMFILES64\Gehenna2035\ROMneziaQnD"
    StrCpy $BundleDir "$COMMONFILES64\VST3\${BUNDLE_NAME}"
    StrCpy $AppNext "$AppDir.qnd-next"
    StrCpy $BundleNext "$BundleDir.qnd-next"
    StrCpy $AppOld "$AppDir.qnd-old"
    StrCpy $BundleOld "$BundleDir.qnd-old"
    StrCpy $RecoveryDir "$AppDir.qnd-recovery"
!macroend

!macro AcquireMutex fail
    System::Call 'kernel32::CreateMutexW(p 0, i 1, w "Global\Gehenna2035.ROMnezia.QnD.Setup") p.s ?e'
    Pop $0
    Pop $Mutex
    ${If} $Mutex == 0
    ${OrIf} $0 == 183
        Goto ${fail}
    ${EndIf}
!macroend

!macro CheckProgramPaths fail
    !insertmacro SafePath "$PROGRAMFILES64\Gehenna2035" ${fail}
    !insertmacro SafePath "$AppDir" ${fail}
    !insertmacro SafePath "$AppDir\Notices" ${fail}
    !insertmacro SafePath "$AppDir\${APP_NAME}" ${fail}
    !insertmacro SafePath "$COMMONFILES64\VST3" ${fail}
    !insertmacro SafePath "$BundleDir" ${fail}
    !insertmacro SafePath "$BundleDir\Contents" ${fail}
    !insertmacro SafePath "$BundleDir\Contents\Resources" ${fail}
    !insertmacro SafePath "$BundleDir\Contents\x86_64-win" ${fail}
    !insertmacro SafePath "$BundleDir\${BINARY}" ${fail}
    !insertmacro SafePath "$BundleDir\${MODULE}" ${fail}
    !insertmacro SafePath "$AppDir\Uninstall.exe" ${fail}
!macroend

!macro OwnedEntries dir permitted fail
    FindFirst $0 $1 "${dir}\*"
    ${While} $1 != ""
        ${StrStr} $2 "${permitted}" "|$1|"
        ${If} $2 == ""
            FindClose $0
            Goto ${fail}
        ${EndIf}
        ClearErrors
        FindNext $0 $1
    ${EndWhile}
    FindClose $0
!macroend

!macro CleanApp path
    Delete "${path}\${APP_NAME}"
    Delete "${path}\Uninstall.exe"
    Delete "${path}\Notices\Munt-SHA1-Notice.txt"
    Delete "${path}\Notices\Third-Party-Library-Notices.txt"
    Delete "${path}\Notices\NSIS-Notice.txt"
    Delete "${path}\Notices\LICENSE-QnD.txt"
    RMDir "${path}\Notices"
    RMDir "${path}"
!macroend

!macro CleanBundle path
    Delete "${path}\${BINARY}"
    Delete "${path}\${MODULE}"
    RMDir "${path}\Contents\x86_64-win"
    RMDir "${path}\Contents\Resources"
    RMDir "${path}\Contents"
    RMDir "${path}"
!macroend

!macro LegacyPin code hash version
    ${If} $PriorProduct == "${code}"
        StrCpy $ExpectedHash "${hash}"
        StrCpy $PriorVersion "${version}"
    ${EndIf}
!macroend

Function .onInit
    ${IfNot} ${RunningX64}
        SetErrorLevel 1633
        Quit
    ${EndIf}
    !insertmacro SetMachinePaths
    !insertmacro AcquireMutex busy
    Return
busy:
    SetErrorLevel 1618
    Quit
FunctionEnd

Function DetectLegacy
    StrCpy $PriorProduct ""
    StrCpy $1 ""
    StrCpy $2 0
    ${Do}
        System::Call '$SYSDIR\msi.dll::MsiEnumRelatedProductsW(w "${LEGACY_UPGRADE_CODE}", i 0, i r2, w .r1) i.r0'
        ${If} $0 == 259
            Return
        ${EndIf}
        ${If} $0 != 0
            Goto invalid
        ${EndIf}
        System::Call '$SYSDIR\msi.dll::MsiQueryProductStateW(w r1) i.r0'
        ${If} $0 == 5
            ${If} $PriorProduct != ""
                Goto invalid
            ${EndIf}
            StrCpy $PriorProduct $1
        ${EndIf}
        IntOp $2 $2 + 1
    ${Loop}
invalid:
    StrCpy $FailureCode 1610
FunctionEnd

Function ReadBootId
    StrCpy $BootId ""
    System::Alloc 48
    Pop $0
    ${If} $0 == 0
        Return
    ${EndIf}
    ; SystemTimeOfDayInformation gives the boot FILETIME for this session.
    System::Call 'ntdll::NtQuerySystemInformation(i 3, p r0, i 48, p 0) i.r1'
    ${If} $1 == 0
        System::Call '*$0(l .r1)'
        StrCpy $BootId $1
    ${EndIf}
    System::Free $0
FunctionEnd

Function LoadLegacyPin
    StrCpy $ExpectedHash ""
    !insertmacro LegacyPins
    ${If} $ExpectedHash == ""
        StrCpy $FailureCode 1619
        Return
    ${EndIf}
    ${VersionCompare} "$PriorVersion" "${QND_VERSION}" $0
    ${If} $0 == 1
        StrCpy $FailureCode 1638
    ${EndIf}
FunctionEnd

Function VerifyRecoveryFile
    nsExec::ExecToStack /TIMEOUT=60000 '"$WINDIR\Sysnative\certutil.exe" -hashfile "$RecoveryDir\Previous.msi" SHA256'
    Pop $0
    Pop $1
    ${If} $0 == 0
        ${StrRep} $1 "$1" " " ""
        ${StrCase} $1 "$1" "L"
        ${StrStr} $2 "$1" "$\n$ExpectedHash$\r$\n"
        ${If} $2 != ""
            Return
        ${EndIf}
    ${EndIf}
    StrCpy $FailureCode 1619
FunctionEnd

Function VerifyRecoverySource
    GetFullPathName $RecoveryPath "$RecoveryPath"
    ${GetRoot} "$RecoveryPath" $1
    StrLen $0 $1
    ${If} $0 != 2
        Goto invalid
    ${EndIf}
    System::Call 'kernel32::GetDriveTypeW(w "$1\") i.r0'
    ${If} $0 != 2
    ${AndIf} $0 != 3
        Goto invalid
    ${EndIf}
    StrCpy $2 $RecoveryPath
    ${Do}
        StrLen $0 $2
        ${If} $0 <= 3
            Return
        ${EndIf}
        System::Call 'kernel32::GetFileAttributesW(w r2) i.r0'
        ${If} $0 == -1
            Goto invalid
        ${EndIf}
        IntOp $0 $0 & 0x400
        ${If} $0 != 0
            Goto invalid
        ${EndIf}
        ${GetParent} "$2" $3
        ${If} $3 == ""
        ${OrIf} $3 == $2
            Goto invalid
        ${EndIf}
        StrCpy $2 $3
    ${Loop}
invalid:
    StrCpy $FailureCode 1619
FunctionEnd

Function CreateProtectedRecovery
    ; Restrict the verified rollback package to SYSTEM and administrators.
    ; The archive supplied by an unelevated caller is not trusted until this
    ; copy has been staged and authenticated.
    System::Call '$SYSDIR\advapi32.dll::ConvertStringSecurityDescriptorToSecurityDescriptorW(w "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", i 1, *p .r0, p 0) i.r1'
    ${If} $1 == 0
        Goto invalid
    ${EndIf}
    ; The pinned Unicode NSIS 3.13 stub is x86. SECURITY_ATTRIBUTES is 12 bytes.
    System::Call '*(i 12, p r0, i 0) p.r1'
    ${If} $1 == 0
        System::Call 'kernel32::LocalFree(p r0)'
        Goto invalid
    ${EndIf}
    System::Call 'kernel32::CreateDirectoryW(w "$RecoveryDir", p r1) i.r2'
    System::Free $1
    System::Call 'kernel32::LocalFree(p r0)'
    ${If} $2 == 0
        Goto invalid
    ${EndIf}
    StrCpy $RecoveryCreated 1
    Return
invalid:
    StrCpy $FailureCode 1619
FunctionEnd

Function PrepareRecovery
    Call LoadLegacyPin
    ${If} $FailureCode != 0
        Return
    ${EndIf}
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/LEGACY=" $RecoveryPath
    ${If} ${Errors}
        Goto invalid
    ${EndIf}
    ClearErrors
    ${GetOptions} $0 "/LEGACY-SHA256=" $1
    ${If} ${Errors}
    ${OrIf} $1 != $ExpectedHash
        Goto invalid
    ${EndIf}
    Call VerifyRecoverySource
    ${If} $FailureCode != 0
        Return
    ${EndIf}
    ; Save the previous MSI feature selection for an exact rollback.
    System::Call '$SYSDIR\msi.dll::MsiQueryFeatureStateW(w "$PriorProduct", w "VST3") i.r0'
    System::Call '$SYSDIR\msi.dll::MsiQueryFeatureStateW(w "$PriorProduct", w "Standalone") i.r1'
    StrCpy $PriorFeatures ""
    ${If} $0 == 3
        StrCpy $PriorFeatures "VST3"
    ${EndIf}
    ${If} $1 == 3
        ${If} $PriorFeatures == ""
            StrCpy $PriorFeatures "Standalone"
        ${Else}
            StrCpy $PriorFeatures "VST3,Standalone"
        ${EndIf}
    ${EndIf}
    ${If} $PriorFeatures == ""
        Goto invalid
    ${EndIf}
    Call CreateProtectedRecovery
    ${If} $FailureCode != 0
        Return
    ${EndIf}
    ; Copy and authenticate in the machine-owned directory before elevation
    ; ever hands the recovery package to Windows Installer.
    System::Call 'kernel32::CopyFileW(w "$RecoveryPath", w "$RecoveryDir\Previous.msi", i 1) i.r0'
    ${If} $0 == 0
        Goto invalid
    ${EndIf}
    Call VerifyRecoveryFile
    ${If} $FailureCode != 0
        Return
    ${EndIf}
    Call ReadBootId
    ${If} $BootId == ""
        Goto invalid
    ${EndIf}
    ClearErrors
    WriteINIStr "$RecoveryDir\Previous.ini" "Transition" "Product" "$PriorProduct"
    WriteINIStr "$RecoveryDir\Previous.ini" "Transition" "Features" "$PriorFeatures"
    WriteINIStr "$RecoveryDir\Previous.ini" "Transition" "Boot" "$BootId"
    ${If} ${Errors}
        Goto invalid
    ${EndIf}
    Return
invalid:
    StrCpy $FailureCode 1619
FunctionEnd

Function ResumeAfterRestart
    !insertmacro SafePath "$RecoveryDir" invalid
    !insertmacro SafePath "$RecoveryDir\Previous.ini" invalid
    !insertmacro SafePath "$RecoveryDir\Previous.msi" invalid
    ReadINIStr $0 "$RecoveryDir\Previous.ini" "Transition" "Phase"
    ${If} $0 != "restart"
        Goto invalid
    ${EndIf}
    Call ReadBootId
    ReadINIStr $0 "$RecoveryDir\Previous.ini" "Transition" "Boot"
    ${If} $BootId == ""
    ${OrIf} $0 == ""
        Goto invalid
    ${EndIf}
    ${If} $BootId == $0
        StrCpy $FailureCode 3010
        Return
    ${EndIf}
    ${If} $PriorProduct != ""
        Goto invalid
    ${EndIf}
    ReadINIStr $PriorProduct "$RecoveryDir\Previous.ini" "Transition" "Product"
    ReadINIStr $PriorFeatures "$RecoveryDir\Previous.ini" "Transition" "Features"
    ${If} $PriorFeatures != "VST3"
    ${AndIf} $PriorFeatures != "Standalone"
    ${AndIf} $PriorFeatures != "VST3,Standalone"
        Goto invalid
    ${EndIf}
    Call LoadLegacyPin
    ${If} $FailureCode != 0
        Goto invalid
    ${EndIf}
    Call VerifyRecoveryFile
    ${If} $FailureCode != 0
        Goto invalid
    ${EndIf}
    StrCpy $LegacyRemoved 1
    Return
invalid:
    StrCpy $FailureCode 1627
FunctionEnd

Function Stage
    ClearErrors
    SetOutPath "$AppNext"
    File "${QND_PAYLOAD}\Standalone\${APP_NAME}"
    SetOutPath "$AppNext\Notices"
    File "${QND_LICENSES}\Munt-SHA1-Notice.txt"
    File "${QND_LICENSES}\Third-Party-Library-Notices.txt"
    File /oname=LICENSE-QnD.txt "${QND_AGPL}"
    File "NSIS-Notice.txt"
    WriteUninstaller "$AppNext\Uninstall.exe"
    SetOutPath "$BundleNext\Contents\x86_64-win"
    File "${QND_PAYLOAD}\VST3\${BUNDLE_NAME}\${BINARY}"
    SetOutPath "$BundleNext\Contents\Resources"
    File "${QND_PAYLOAD}\VST3\${BUNDLE_NAME}\${MODULE}"
    ${If} ${Errors}
        StrCpy $FailureCode 1603
    ${EndIf}
    SetOutPath "$PROGRAMFILES64"
FunctionEnd

Function Rollback
    ${If} $WroteShortcut == 1
        Delete "$SMPROGRAMS\${SHORTCUT}"
    ${EndIf}
    ${If} $MovedNewBundle == 1
        !insertmacro CleanBundle "$BundleDir"
    ${EndIf}
    ${If} $MovedNewApp == 1
        !insertmacro CleanApp "$AppDir"
    ${EndIf}
    ClearErrors
    ${If} $MovedOldApp == 1
        Rename "$AppOld" "$AppDir"
    ${EndIf}
    ${If} $MovedOldBundle == 1
        Rename "$BundleOld" "$BundleDir"
    ${EndIf}
    ${If} ${Errors}
        StrCpy $FailureCode 1627
        Return
    ${EndIf}
    ${If} $LegacyRemoved == 1
        ClearErrors
        ExecWait '"$WINDIR\Sysnative\msiexec.exe" /i "$RecoveryDir\Previous.msi" ADDLOCAL=$PriorFeatures /qn /norestart' $MsiResult
        ${If} ${Errors}
        ${OrIf} $MsiResult != 0
            StrCpy $FailureCode 1627
        ${EndIf}
    ${EndIf}
FunctionEnd

Function RegisterInstall
    ; DisplayVersion is written last, so failed upgrades still advertise the
    ; previous installed version while the directory swap is rolled back.
    ClearErrors
    WriteRegStr HKLM "${ARP}" "DisplayName" "ROMnézia Designer QnD"
    WriteRegStr HKLM "${ARP}" "Publisher" "Gehenna Audio"
    WriteRegStr HKLM "${ARP}" "DisplayIcon" "$AppDir\${APP_NAME}"
    WriteRegStr HKLM "${ARP}" "InstallLocation" "$AppDir"
    WriteRegStr HKLM "${ARP}" "UninstallString" '$\"$AppDir\Uninstall.exe$\"'
    WriteRegStr HKLM "${ARP}" "QuietUninstallString" '$\"$AppDir\Uninstall.exe$\" /S'
    WriteRegDWORD HKLM "${ARP}" "NoModify" 1
    WriteRegDWORD HKLM "${ARP}" "NoRepair" 1
    ${If} ${Errors}
        Goto failed
    ${EndIf}
    WriteRegStr HKLM "${ARP}" "DisplayVersion" "${QND_VERSION}"
    ${IfNot} ${Errors}
        Return
    ${EndIf}
failed:
    StrCpy $FailureCode 1603
FunctionEnd

Section "Programs"
    StrCpy $FailureCode 0
    !insertmacro CheckProgramPaths unsafe
    !insertmacro ProgramUnlocked "$AppDir\${APP_NAME}" locked
    !insertmacro ProgramUnlocked "$BundleDir\${BINARY}" locked
    ; Staging and backup locations are reserved for this installer. Stop on
    ; any interrupted handoff that still needs recovery.
    ${If} ${FileExists} "$AppNext\."
    ${OrIf} ${FileExists} "$BundleNext\."
    ${OrIf} ${FileExists} "$AppOld\."
    ${OrIf} ${FileExists} "$BundleOld\."
        SetErrorLevel 1627
        Quit
    ${EndIf}
    Call DetectLegacy
    ${If} $FailureCode != 0
        Goto failed
    ${EndIf}
    ${If} ${FileExists} "$RecoveryDir\."
        Call ResumeAfterRestart
        ${If} $FailureCode != 0
            SetErrorLevel $FailureCode
            Quit
        ${EndIf}
    ${EndIf}
    ReadRegStr $R8 HKLM "${ARP}" "DisplayVersion"
    ${If} $R8 != ""
        ${If} $PriorProduct != ""
            Goto unsafe
        ${EndIf}
        ${VersionCompare} "$R8" "${QND_VERSION}" $0
        ${If} $0 == 1
            SetErrorLevel 1638
            Quit
        ${EndIf}
    ${ElseIf} $PriorProduct == ""
        ; Unmanaged product files cannot be overwritten or adopted.
        ${If} ${FileExists} "$AppDir\${APP_NAME}"
        ${OrIf} ${FileExists} "$BundleDir\${BINARY}"
        ${OrIf} ${FileExists} "$AppDir\Uninstall.exe"
            Goto unsafe
        ${EndIf}
    ${EndIf}
    ; Custom files are not part of a QnD upgrade. Stop before staging or
    ; renaming the program directories if they contain user-managed files.
    !insertmacro OwnedEntries "$AppDir" "|.|..|${APP_NAME}|Uninstall.exe|Notices|" unsafe
    !insertmacro OwnedEntries "$AppDir\Notices" "|.|..|Munt-SHA1-Notice.txt|Third-Party-Library-Notices.txt|WiXUI-MS-RL-Notice.txt|NSIS-Notice.txt|LICENSE-QnD.txt|" unsafe
    !insertmacro OwnedEntries "$BundleDir" "|.|..|Contents|" unsafe
    !insertmacro OwnedEntries "$BundleDir\Contents" "|.|..|Resources|x86_64-win|" unsafe
    !insertmacro OwnedEntries "$BundleDir\Contents\Resources" "|.|..|moduleinfo.json|" unsafe
    !insertmacro OwnedEntries "$BundleDir\Contents\x86_64-win" "|.|..|${BUNDLE_NAME}|" unsafe
    Call Stage
    ${If} $FailureCode != 0
        Goto failed
    ${EndIf}
    ${If} $PriorProduct != ""
    ${AndIf} $LegacyRemoved != 1
        Call PrepareRecovery
        ${If} $FailureCode != 0
            Goto failed
        ${EndIf}
        ClearErrors
        ExecWait '"$WINDIR\Sysnative\msiexec.exe" /x $PriorProduct /qn /norestart' $MsiResult
        ${If} ${Errors}
            StrCpy $FailureCode 1603
            Goto failed
        ${EndIf}
        ${If} $MsiResult == 3010
        ${OrIf} $MsiResult == 1641
            ; A reboot can still be applying an MSI operation. Keep the
            ; authenticated recovery package and leave library state alone.
            ClearErrors
            WriteINIStr "$RecoveryDir\Previous.ini" "Transition" "Phase" "restart"
            ${If} ${Errors}
                StrCpy $FailureCode 1627
            ${Else}
                StrCpy $FailureCode 3010
            ${EndIf}
            Goto failed
        ${EndIf}
        ${If} $MsiResult != 0
            StrCpy $FailureCode $MsiResult
            Goto failed
        ${EndIf}
        StrCpy $LegacyRemoved 1
    ${EndIf}
    ${If} $LegacyRemoved == 1
        ; A removed MSI has to release the target files before this engine
        ; takes ownership. Empty directories may be left by other tools.
        RMDir "$AppDir\Notices"
        RMDir "$AppDir"
        RMDir "$BundleDir\Contents\x86_64-win"
        RMDir "$BundleDir\Contents\Resources"
        RMDir "$BundleDir\Contents"
        RMDir "$BundleDir"
        ${If} ${FileExists} "$AppDir\."
        ${OrIf} ${FileExists} "$BundleDir\."
            StrCpy $FailureCode 1603
            Goto failed
        ${EndIf}
    ${Else}
        ${If} ${FileExists} "$AppDir\."
            ClearErrors
            Rename "$AppDir" "$AppOld"
            ${If} ${Errors}
                Goto swap_failed
            ${EndIf}
            StrCpy $MovedOldApp 1
        ${EndIf}
        ${If} ${FileExists} "$BundleDir\."
            ClearErrors
            Rename "$BundleDir" "$BundleOld"
            ${If} ${Errors}
                Goto swap_failed
            ${EndIf}
            StrCpy $MovedOldBundle 1
        ${EndIf}
    ${EndIf}
    ClearErrors
    Rename "$AppNext" "$AppDir"
    ${If} ${Errors}
        Goto swap_failed
    ${EndIf}
    StrCpy $MovedNewApp 1
    ClearErrors
    Rename "$BundleNext" "$BundleDir"
    ${If} ${Errors}
        Goto swap_failed
    ${EndIf}
    StrCpy $MovedNewBundle 1
    ${IfNot} ${FileExists} "$SMPROGRAMS\${SHORTCUT}"
        ClearErrors
        SetOutPath "$AppDir"
        CreateShortcut "$SMPROGRAMS\${SHORTCUT}" "$AppDir\${APP_NAME}"
        SetOutPath "$PROGRAMFILES64"
        ${If} ${Errors}
            Goto swap_failed
        ${EndIf}
        StrCpy $WroteShortcut 1
    ${EndIf}
    Call RegisterInstall
    ${If} $FailureCode != 0
        ${If} $R8 == ""
            DeleteRegKey HKLM "${ARP}"
        ${EndIf}
        Goto failed
    ${EndIf}
    !insertmacro CleanApp "$AppOld"
    !insertmacro CleanBundle "$BundleOld"
    Delete "$RecoveryDir\Previous.msi"
    Delete "$RecoveryDir\Previous.ini"
    RMDir "$RecoveryDir"
    SetErrorLevel 0
    Goto end_section
swap_failed:
    StrCpy $FailureCode 32
failed:
    Call Rollback
    !insertmacro CleanApp "$AppNext"
    !insertmacro CleanBundle "$BundleNext"
    ${If} $RecoveryCreated == 1
    ${OrIf} $LegacyRemoved == 1
        ${If} $FailureCode != 1627
        ${AndIf} $FailureCode != 3010
            Delete "$RecoveryDir\Previous.msi"
            Delete "$RecoveryDir\Previous.ini"
            RMDir "$RecoveryDir"
        ${EndIf}
    ${EndIf}
    SetErrorLevel $FailureCode
    Quit
unsafe:
    SetErrorLevel 1610
    Quit
locked:
    SetErrorLevel 32
    Quit
end_section:
SectionEnd

Function un.onInit
    !insertmacro SetMachinePaths
    !insertmacro AcquireMutex busy
    Return
busy:
    SetErrorLevel 1618
    Quit
FunctionEnd

Page instfiles
UninstPage uninstConfirm
UninstPage instfiles

Section "Uninstall"
    !insertmacro CheckProgramPaths unsafe
    !insertmacro ProgramUnlocked "$AppDir\${APP_NAME}" locked
    !insertmacro ProgramUnlocked "$BundleDir\${BINARY}" locked
    ; NSIS runs its uninstaller from a temporary copy. Explicitly remove only
    ; files this installer owns. User programs and libraries are separate.
    ClearErrors
    Delete "$BundleDir\${BINARY}"
    Delete "$AppDir\${APP_NAME}"
    ${If} ${Errors}
        Goto locked
    ${EndIf}
    !insertmacro CleanBundle "$BundleDir"
    !insertmacro CleanApp "$AppDir"
    Delete "$SMPROGRAMS\${SHORTCUT}"
    DeleteRegKey HKLM "${ARP}"
    SetErrorLevel 0
    Goto end_uninstall
unsafe:
    SetErrorLevel 1610
    Quit
locked:
    IfSilent +2
    MessageBox MB_OK|MB_ICONEXCLAMATION "Close ROMnézia QnD and your DAW, then try again."
    SetErrorLevel 32
    Quit
end_uninstall:
SectionEnd

