; The Windows installer. packaging/package.py writes the list of plugins (${GENERATED}) and compiles this file.
;
; Command line, for unattended use:
;   setup.exe /S                               the same choice as last time, or the defaults
;   /VST3=all|none|Prism,LBass                 which VST3 plugins, the others are removed;  /VST2=... the same for VST2
;   /VST3DIR="D:\VST3"                         VST3 folder, the plugins go to its subfolder Zvelta
;   /VST2DIR="D:\VstPlugins"                   VST2 folder, the plugins go to its subfolder Zvelta too
;   /D=D:\Tools\Zvelta                         folder of the uninstaller (last option, without quotes)
; Exit code: 0 = done, 1 = cancelled, 2 = nothing or not everything was installed.
;
; What is installed where is kept in the registry, one key per plugin: Plugins\<name>, VST3 = file, VST2 = file
; (empty = offered, but not wanted). Only files recorded there are ever removed.

Unicode true
SetCompressor /SOLID lzma
!include MUI2.nsh
!include LogicLib.nsh
!include Sections.nsh
!include FileFunc.nsh
!include WordFunc.nsh
!include x64.nsh
!include "${GENERATED}"      ; VERSION DIST GENERATED_DIR OUT_FILE LEGACY_VST2 and the macro EachPlugin

!ifdef TEST                 ; for packaging/windows/test_installer.py: no administrator, registry keys of its own
  RequestExecutionLevel user
  !define ROOT HKCU
  !define ID "ZveltaTest"
!else
  RequestExecutionLevel admin
  !define ROOT HKLM
  !define ID "Zvelta"
!endif
!define KEY "Software\${ID}"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${ID}"

Name "Zvelta plugins"
OutFile "${OUT_FILE}"
BrandingText "Zvelta ${VERSION}"
ManifestDPIAware true
VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Zvelta"
VIAddVersionKey "CompanyName" "Zvelta"
VIAddVersionKey "FileDescription" "Zvelta plugins ${VERSION} setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" ""

Var Vst3Dir
Var Vst2Dir     ; always ends in \Zvelta: other makers may have a file of the same name in the folder above
Var Want3       ; /VST3= and /VST2=, as ",name,name,"
Var Want2
Var Old         ; the file recorded by the last installation
Var New         ; the file to install now, empty if not ticked
Var Twin        ; a second copy of ours, to be removed: in the folder Zvelta while $New is at the place of the early versions
Var Count
Var Size

!define MUI_ICON "${GENERATED_DIR}\zvelta.ico"
!define MUI_UNICON "${GENERATED_DIR}\zvelta.ico"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "${GENERATED_DIR}\header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "${GENERATED_DIR}\header.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP "${GENERATED_DIR}\side.bmp"
!define MUI_ABORTWARNING

!define MUI_PAGE_HEADER_TEXT "Choose your plugins"
!define MUI_PAGE_HEADER_SUBTEXT "VST3 first; the VST2 versions are at the end of the list."
!define MUI_COMPONENTSPAGE_NODESC
!define MUI_COMPONENTSPAGE_TEXT_TOP "Tick the plugins you want, then click Next. An installed plugin that you untick is removed. VST2 is only for hosts that cannot load VST3."
!insertmacro MUI_PAGE_COMPONENTS
!define MUI_PAGE_CUSTOMFUNCTION_PRE SkipWithoutVst2
!define MUI_PAGE_HEADER_TEXT "VST2 folder"
!define MUI_PAGE_HEADER_SUBTEXT "Where does your host look for VST2 plugins?"
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE Vst2DirInZvelta
!define MUI_DIRECTORYPAGE_TEXT_TOP "Choose a folder that your host scans for VST2 plugins. The ticked VST2 plugins go to its subfolder Zvelta.$\r$\n$\r$\nThe VST3 plugins go to the standard folder, which every host knows: $Vst3Dir\Zvelta"
!define MUI_DIRECTORYPAGE_TEXT_DESTINATION "VST2 folder"
!define MUI_DIRECTORYPAGE_VARIABLE $Vst2Dir
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "Zvelta is ready"
!define MUI_FINISHPAGE_TEXT "Start your DAW, or let it scan for plugins again. The plugins are listed under Zvelta.$\r$\n$\r$\nTo change the selection, run this setup again. To remove everything: Windows settings, Apps, Zvelta plugins."
!insertmacro MUI_PAGE_FINISH
!define MUI_UNCONFIRMPAGE_TEXT_TOP "This removes the plugins that the Zvelta setup installed. Your own presets and settings stay."
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; ------------------------------------------------------------ shared by setup and uninstaller
!macro SharedFunctions UN
; $R0 = file. Returns when it can be replaced; ends the setup if the user gives up.
Function ${UN}WaitUntilFree
  ${IfNot} ${FileExists} "$R0"
    Return
  ${EndIf}
  SetFileAttributes "$R0" NORMAL
  retry:
  ClearErrors
  FileOpen $R9 "$R0" a
  ${If} ${Errors}
    ${GetFileName} "$R0" $R8
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$R8 is in use, so it cannot be replaced or removed.$\r$\n$\r$\nClose your DAW (Ableton Live, Reaper, FL Studio ...) and every other program that has loaded the plugin, then click Retry.$\r$\n$\r$\n$R0" /SD IDCANCEL IDRETRY retry
    SetErrorLevel 2
    Abort "Nothing was changed, because this file is in use: $R0"
  ${EndIf}
  FileClose $R9
FunctionEnd

; $R0 = file. Deletes it and then the folders that belonged to it, as far as they are empty.
Function ${UN}RemoveFile
  DetailPrint "Remove $R0"
  Delete "$R0"
  up:
  ${GetParent} "$R0" $R0
  ${GetFileName} "$R0" $R8
  StrCpy $R9 $R8 "" -5
  ${If} $R8 == "Zvelta"
  ${OrIf} $R8 == "Contents"
  ${OrIf} $R8 == "x86_64-win"
  ${OrIf} $R9 == ".vst3"
    RMDir "$R0"
    Goto up
  ${EndIf}
FunctionEnd
!macroend
!insertmacro SharedFunctions ""
!insertmacro SharedFunctions "un."

; ------------------------------------------------------------ where a plugin goes
; Normally <VST3>\Zvelta\<name>.vst3 and <VST2 folder>\<name>.dll. The first versions were sorted by category; a copy
; at exactly that place is updated there and the one in Zvelta ($Twin) goes, or the DAW would find the plugin twice.
!define FILE_IN_BUNDLE "Contents\x86_64-win"
!macro PathOfVST3 NAME CATEGORY
  StrCpy $New "$Vst3Dir\${CATEGORY}\${NAME}.vst3\${FILE_IN_BUNDLE}\${NAME}.vst3"
  StrCpy $Twin "$Vst3Dir\Zvelta\${NAME}.vst3\${FILE_IN_BUNDLE}\${NAME}.vst3"
  !insertmacro ChoosePath
!macroend
!macro PathOfVST2 NAME CATEGORY
  StrCpy $New "${LEGACY_VST2}\${CATEGORY}\${NAME}.dll"
  StrCpy $Twin "$Vst2Dir\${NAME}.dll"
  !insertmacro ChoosePath
!macroend
!macro ChoosePath
  ${IfNot} ${FileExists} "$New"
    StrCpy $New $Twin
    StrCpy $Twin ""
  ${EndIf}
!macroend

!macro GetOldAndNew KIND NAME CATEGORY
  ReadRegStr $Old ${ROOT} "${KEY}\Plugins\${NAME}" "${KIND}"
  StrCpy $New ""
  StrCpy $Twin ""
  ${If} ${SectionIsSelected} ${${KIND}_${NAME}}
    !insertmacro PathOf${KIND} "${NAME}" "${CATEGORY}"
  ${EndIf}
!macroend

; ------------------------------------------------------------ sections
Section "-prepare"
  Call Prepare
SectionEnd

!macro PluginSection KIND NAME CATEGORY SOURCE FLAG
  Section ${FLAG} "${NAME}  (${CATEGORY})" ${KIND}_${NAME}
    !insertmacro PathOf${KIND} "${NAME}" "${CATEGORY}"
    ${GetParent} "$New" $R0
    ClearErrors
    SetOutPath "$R0"
    File "${DIST}\${SOURCE}"
    ${If} ${Errors}
      SetErrorLevel 2
      Abort "$New could not be written."
    ${EndIf}
    WriteRegStr ${ROOT} "${KEY}\Plugins\${NAME}" "${KIND}" "$New"
    SetOutPath "$INSTDIR"
  SectionEnd
!macroend
!macro Vst3Section NAME CATEGORY VST2_DEFAULT
  !insertmacro PluginSection VST3 "${NAME}" "${CATEGORY}" "VST3\${NAME}.vst3\${FILE_IN_BUNDLE}\${NAME}.vst3" ""
!macroend
!macro Vst2Section NAME CATEGORY VST2_DEFAULT
  !insertmacro PluginSection VST2 "${NAME}" "${CATEGORY}" "VST2\${NAME}.dll" "/o"
!macroend

SectionGroup /e "VST3 plugins"
  !insertmacro EachPlugin Vst3Section
SectionGroupEnd
SectionGroup "VST2 versions, only for older hosts"
  !insertmacro EachPlugin Vst2Section
SectionGroupEnd

; Before anything changes: is every file free? Then remove what is no longer wanted, and register the uninstaller.
!macro CheckFiles KIND NAME CATEGORY
  !insertmacro GetOldAndNew ${KIND} "${NAME}" "${CATEGORY}"
  StrCpy $R0 $Old
  Call WaitUntilFree
  StrCpy $R0 $New
  Call WaitUntilFree
  StrCpy $R0 $Twin
  Call WaitUntilFree
  ${If} "$Old$New" != ""
    IntOp $Count $Count + 1
  ${EndIf}
  ${If} $New != ""
    SectionGetSize ${${KIND}_${NAME}} $R0
    IntOp $Size $Size + $R0
  ${EndIf}
!macroend
!macro RemoveOld KIND NAME CATEGORY
  !insertmacro GetOldAndNew ${KIND} "${NAME}" "${CATEGORY}"
  ${If} $New == ""
  ${OrIf} $Old != $New
    ${If} $Old != ""
      StrCpy $R0 $Old
      Call RemoveFile
    ${EndIf}
    WriteRegStr ${ROOT} "${KEY}\Plugins\${NAME}" "${KIND}" ""     ; PluginSection writes the new one
  ${EndIf}
  ${If} ${FileExists} "$Twin"
    StrCpy $R0 $Twin
    Call RemoveFile
  ${EndIf}
!macroend
!macro CheckPlugin NAME CATEGORY VST2_DEFAULT
  !insertmacro CheckFiles VST3 "${NAME}" "${CATEGORY}"
  !insertmacro CheckFiles VST2 "${NAME}" "${CATEGORY}"
!macroend
!macro PreparePlugin NAME CATEGORY VST2_DEFAULT
  !insertmacro RemoveOld VST3 "${NAME}" "${CATEGORY}"
  !insertmacro RemoveOld VST2 "${NAME}" "${CATEGORY}"
!macroend
Function Prepare
  StrCpy $Count 0
  StrCpy $Size 0
  !insertmacro EachPlugin CheckPlugin
  ${If} $Count = 0
    SetErrorLevel 2
    Abort "No plugin is selected."
  ${EndIf}

  ReadRegStr $R0 ${ROOT} "${UNINSTALL_KEY}" "InstallLocation"
  ${If} $R0 != ""
  ${AndIf} $R0 != $INSTDIR              ; another /D= than last time: only one uninstaller may stay
    Delete "$R0\LICENSES.txt"
    Delete "$R0\uninstall.exe"
    RMDir "$R0"
  ${EndIf}
  SetOutPath "$INSTDIR"
  File "${GENERATED_DIR}\LICENSES.txt"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr ${ROOT} "${KEY}" "Vst3Dir" "$Vst3Dir"
  WriteRegStr ${ROOT} "${KEY}" "Vst2Dir" "$Vst2Dir"
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "DisplayName" "Zvelta plugins"
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "Publisher" "Zvelta"
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\uninstall.exe"
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr ${ROOT} "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD ${ROOT} "${UNINSTALL_KEY}" "EstimatedSize" $Size
  WriteRegDWORD ${ROOT} "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD ${ROOT} "${UNINSTALL_KEY}" "NoRepair" 1
  !insertmacro EachPlugin PreparePlugin
FunctionEnd

; ------------------------------------------------------------ start: folders and ticks
!macro Tick KIND NAME CATEGORY DEFAULT LIST
  ClearErrors
  ReadRegStr $Old ${ROOT} "${KEY}\Plugins\${NAME}" "${KIND}"
  ${If} ${Errors}                       ; never offered before
    StrCpy $R0 ${DEFAULT}
    !insertmacro PathOf${KIND} "${NAME}" "${CATEGORY}"
    ${If} ${FileExists} "$New"
      StrCpy $R0 1                      ; there already, copied by hand or by an early version
    ${EndIf}
  ${ElseIf} $Old == ""
    StrCpy $R0 0
  ${Else}
    StrCpy $R0 1
  ${EndIf}
  ${If} ${LIST} == ",all,"
    StrCpy $R0 1
  ${ElseIf} ${LIST} != ",,"
    ClearErrors
    ${WordFind} "${LIST}" "," "E/${NAME}" $R1
    StrCpy $R0 1
    ${If} ${Errors}
      StrCpy $R0 0
    ${EndIf}
  ${EndIf}
  ${If} $R0 = 1
    !insertmacro SelectSection ${${KIND}_${NAME}}
  ${Else}
    !insertmacro UnselectSection ${${KIND}_${NAME}}
  ${EndIf}
!macroend
!macro TickPlugin NAME CATEGORY VST2_DEFAULT
  !insertmacro Tick VST3 "${NAME}" "${CATEGORY}" 1 $Want3
  !insertmacro Tick VST2 "${NAME}" "${CATEGORY}" ${VST2_DEFAULT} $Want2
!macroend

; $R0 = ",name,name,". A wrong name must stop the setup: it would remove every plugin that is not in the list.
!macro CutName NAME CATEGORY VST2_DEFAULT
  ${WordReplace} $R0 ",${NAME}," "," "+*" $R0
!macroend
Function CheckNames
  ${If} $R0 == ",all,"
  ${OrIf} $R0 == ",none,"
    Return
  ${EndIf}
  !insertmacro EachPlugin CutName
  ${If} $R0 != ","
  ${AndIf} $R0 != ",,"
    MessageBox MB_OK|MB_ICONSTOP "/VST3= and /VST2= take all, none or plugin names with commas between them, without spaces.$\r$\nNot known: $R0" /SD IDOK
    SetErrorLevel 2
    Quit
  ${EndIf}
FunctionEnd

Function Vst2DirInZvelta
  System::Call 'kernel32::GetFullPathName(t "$Vst2Dir", i ${NSIS_MAX_STRLEN}, t .r0, p 0)'     ; without \. and \..
  StrCpy $Vst2Dir $0
  StrCpy $0 $Vst2Dir 1 -1
  ${If} $0 == "\"
    StrCpy $Vst2Dir $Vst2Dir -1
  ${EndIf}
  ${GetFileName} $Vst2Dir $0
  ${If} $0 != "Zvelta"
    StrCpy $Vst2Dir "$Vst2Dir\Zvelta"
  ${EndIf}
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_OK|MB_ICONSTOP "The plugins need 64-bit Windows." /SD IDOK
    SetErrorLevel 2
    Quit
  ${EndIf}
  SetRegView 64
  ${GetParameters} $R9

  ${If} $INSTDIR == ""                  ; no /D=
    ReadRegStr $INSTDIR ${ROOT} "${UNINSTALL_KEY}" "InstallLocation"
  ${EndIf}
  ${If} $INSTDIR == ""
    StrCpy $INSTDIR "$PROGRAMFILES64\Zvelta"
  ${EndIf}

  ${GetOptions} $R9 "/VST3DIR=" $Vst3Dir
  ${If} $Vst3Dir == ""
    ReadRegStr $Vst3Dir ${ROOT} "${KEY}" "Vst3Dir"
  ${EndIf}
  ${If} $Vst3Dir == ""
    StrCpy $Vst3Dir "$COMMONFILES64\VST3"
  ${EndIf}

  ${GetOptions} $R9 "/VST2DIR=" $Vst2Dir
  ${If} $Vst2Dir == ""
    ReadRegStr $Vst2Dir ${ROOT} "${KEY}" "Vst2Dir"
  ${EndIf}
  ${If} $Vst2Dir == ""                  ; the folder other VST2 installers have agreed on, if there is one
    ReadRegStr $Vst2Dir HKLM "Software\VST" "VSTPluginsPath"
    ${If} $Vst2Dir == ""
      StrCpy $Vst2Dir "$PROGRAMFILES64\VstPlugins"
    ${EndIf}
  ${EndIf}
  Call Vst2DirInZvelta

  ${GetOptions} $R9 "/VST3=" $Want3
  ${GetOptions} $R9 "/VST2=" $Want2
  StrCpy $Want3 ",$Want3,"
  StrCpy $Want2 ",$Want2,"
  StrCpy $R0 $Want3
  Call CheckNames
  StrCpy $R0 $Want2
  Call CheckNames
  !insertmacro EachPlugin TickPlugin
FunctionEnd

!macro CountVst2 NAME CATEGORY VST2_DEFAULT
  ${If} ${SectionIsSelected} ${VST2_${NAME}}
    IntOp $Count $Count + 1
  ${EndIf}
!macroend
Function SkipWithoutVst2
  StrCpy $Count 0
  !insertmacro EachPlugin CountVst2
  ${If} $Count = 0
    Abort
  ${EndIf}
FunctionEnd

; ------------------------------------------------------------ uninstaller
!macro EachRecordedFile STEP              ; also plugins that later versions no longer contain
  StrCpy $R1 0
  ${Do}
    EnumRegKey $R2 ${ROOT} "${KEY}\Plugins" $R1
    ${If} $R2 == ""
      ${Break}
    ${EndIf}
    ReadRegStr $R0 ${ROOT} "${KEY}\Plugins\$R2" "VST3"
    ${If} $R0 != ""
      Call un.${STEP}
    ${EndIf}
    ReadRegStr $R0 ${ROOT} "${KEY}\Plugins\$R2" "VST2"
    ${If} $R0 != ""
      Call un.${STEP}
    ${EndIf}
    IntOp $R1 $R1 + 1
  ${Loop}
!macroend
Function un.onInit
  SetRegView 64
FunctionEnd
Section "Uninstall"
  !insertmacro EachRecordedFile WaitUntilFree
  !insertmacro EachRecordedFile RemoveFile
  Delete "$INSTDIR\LICENSES.txt"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey ${ROOT} "${KEY}"
  DeleteRegKey ${ROOT} "${UNINSTALL_KEY}"
SectionEnd
