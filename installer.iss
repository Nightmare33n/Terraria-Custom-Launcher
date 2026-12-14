; Instalador de Terraria Custom Launcher (Inno Setup 6).
; Compilar:  ISCC.exe installer.iss /DAppVersion=1.0.0
; Lo usa release.ps1; el resultado queda en releases\<version>\.

#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{B6C1E2A4-5D7F-4C3B-9A1E-7F2D8C4B6A10}
AppName=Terraria Custom Launcher
AppVersion={#AppVersion}
AppVerName=Terraria Custom Launcher {#AppVersion}
AppPublisher=Nightmare33n
AppPublisherURL=https://github.com/Nightmare33n/Terraria-Custom-Launcher
AppSupportURL=https://github.com/Nightmare33n/Terraria-Custom-Launcher/issues
AppUpdatesURL=https://github.com/Nightmare33n/Terraria-Custom-Launcher/releases
; En el perfil del usuario: no pide administrador y las actualizaciones automaticas pueden escribir ahi.
PrivilegesRequired=lowest
SetupIconFile=WinUI\app.ico
DefaultDirName={localappdata}\Programs\TerrariaCustomLauncher
DisableProgramGroupPage=yes
DisableDirPage=yes
UninstallDisplayIcon={app}\TerrariaCustomLauncher.exe
UninstallDisplayName=Terraria Custom Launcher
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir=releases\{#AppVersion}
OutputBaseFilename=TerrariaCustomLauncher-v{#AppVersion}-Setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes

[Languages]
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
; Solo los archivos de la app (nunca la configuracion de quien compila)
Source: "WinUI\bin\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion; Excludes: "servidor.ini,*.pdb,*.log,*.lib,*.exp"

[Icons]
Name: "{userprograms}\Terraria Custom Launcher"; Filename: "{app}\TerrariaCustomLauncher.exe"
Name: "{userdesktop}\Terraria Custom Launcher"; Filename: "{app}\TerrariaCustomLauncher.exe"; Tasks: desktopicon

[Registry]
; La app registra el doble clic en .tmpack al abrirse; aqui solo se limpia al desinstalar.
Root: HKCU; Subkey: "Software\Classes\TerrariaCustomLauncher.tmpack"; Flags: uninsdeletekey dontcreatekey

[Run]
Filename: "{app}\TerrariaCustomLauncher.exe"; Description: "{cm:LaunchProgram,Terraria Custom Launcher}"; Flags: nowait postinstall skipifsilent

; Los datos del usuario (Documents\TerrariaServerManager: instancias, respaldos, SteamCMD) no se tocan al desinstalar.
