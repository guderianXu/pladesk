Unicode true
RequestExecutionLevel user
ManifestDPIAware true
!include "LogicLib.nsh"

!ifndef REMOTE_VERSION
  !error "REMOTE_VERSION is required"
!endif
!ifndef REMOTE_RUNTIME_DIR
  !error "REMOTE_RUNTIME_DIR is required"
!endif
!ifndef REMOTE_OUTPUT
  !error "REMOTE_OUTPUT is required"
!endif
!ifndef REMOTE_ICON
  !error "REMOTE_ICON is required"
!endif

Name "PlaDesk"
Caption "安装 PlaDesk ${REMOTE_VERSION}"
OutFile "${REMOTE_OUTPUT}"
InstallDir "$PROGRAMFILES64\PlaDesk Host"
BrandingText "PlaDesk ${REMOTE_VERSION}"
Icon "${REMOTE_ICON}"
WindowIcon on
SetCompressor /SOLID lzma
ShowInstDetails show
AutoCloseWindow true

VIProductVersion "${REMOTE_VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "PlaDesk"
VIAddVersionKey /LANG=2052 "FileDescription" "PlaDesk 安装程序"
VIAddVersionKey /LANG=2052 "FileVersion" "${REMOTE_VERSION}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${REMOTE_VERSION}"
VIAddVersionKey /LANG=2052 "CompanyName" "PlaDesk"

Page instfiles

Section "安装 PlaDesk"
  InitPluginsDir
  SetOutPath "$PLUGINSDIR\PlaDesk"
  File /r "${REMOTE_RUNTIME_DIR}/*.*"

  IfSilent silent_install interactive_install
interactive_install:
  ExecWait '"$PLUGINSDIR\PlaDesk\pladesk-install.exe"' $0
  Goto install_finished
silent_install:
  ExecWait '"$PLUGINSDIR\PlaDesk\pladesk-install.exe" --silent' $0
install_finished:
  ${If} $0 != 0
    IfSilent silent_failure interactive_failure
interactive_failure:
    MessageBox MB_ICONSTOP|MB_OK "PlaDesk 安装没有完成，错误代码：$0。原有版本（如有）已重新打开。"
silent_failure:
    SetErrorLevel $0
    Abort
  ${EndIf}
SectionEnd
