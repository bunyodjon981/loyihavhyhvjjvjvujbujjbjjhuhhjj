Unicode True
!include "MUI2.nsh"

Name "USB Manager Pro"
OutFile "dist_installer\USBManagerPro_Setup_x86.exe"
InstallDir "$LOCALAPPDATA\Programs\USB Manager Pro"
InstallDirRegKey HKCU "Software\USBManagerPro" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma

!define MUI_ICON "assets\usb_manager.ico"
!define MUI_UNICON "assets\usb_manager.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\USBManagerPro.exe"
!define MUI_FINISHPAGE_RUN_TEXT "USB Manager Pro ni hozir ishga tushirish"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Section "USB Manager Pro (32-bit)" SecMain
    SetOutPath "$INSTDIR"

    ; Close running instance if upgrading
    ExecWait 'taskkill /F /IM USBManagerPro.exe'

    File "dist\USBManagerPro.exe"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    ; Save install path & Windows startup auto-run (--tray)
    WriteRegStr HKCU "Software\USBManagerPro" "InstallDir" "$INSTDIR"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "USBManagerPro" '"$INSTDIR\USBManagerPro.exe" --tray'

    ; Register in Windows Apps / Programs & Features (Add/Remove Programs)
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "DisplayName" "USB Manager Pro"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "DisplayIcon" "$INSTDIR\USBManagerPro.exe"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "Publisher" "USB Manager Pro"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "DisplayVersion" "1.0.0"
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "NoModify" 1
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro" "NoRepair" 1

    ; Start Menu & Desktop Shortcuts
    CreateDirectory "$SMPROGRAMS\USB Manager Pro"
    CreateShortcut "$SMPROGRAMS\USB Manager Pro\USB Manager Pro.lnk" "$INSTDIR\USBManagerPro.exe" "" "$INSTDIR\USBManagerPro.exe" 0
    CreateShortcut "$SMPROGRAMS\USB Manager Pro\Uninstall USB Manager Pro.lnk" "$INSTDIR\Uninstall.exe"
    CreateShortcut "$DESKTOP\USB Manager Pro.lnk" "$INSTDIR\USBManagerPro.exe" "" "$INSTDIR\USBManagerPro.exe" 0
SectionEnd

Section "Uninstall"
    ExecWait 'taskkill /F /IM USBManagerPro.exe'
    Delete "$INSTDIR\USBManagerPro.exe"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"

    Delete "$DESKTOP\USB Manager Pro.lnk"
    Delete "$SMPROGRAMS\USB Manager Pro\USB Manager Pro.lnk"
    Delete "$SMPROGRAMS\USB Manager Pro\Uninstall USB Manager Pro.lnk"
    RMDir "$SMPROGRAMS\USB Manager Pro"

    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "USBManagerPro"
    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\USBManagerPro"
    DeleteRegKey HKCU "Software\USBManagerPro"
SectionEnd
