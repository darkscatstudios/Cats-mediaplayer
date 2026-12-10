; ============================================================
;  Cats Mediaplayer — instalador
;  Compilar con:  iscc CatsMediaplayer.iss
;  Requiere: payload\ (app + DLLs + assets) y la arte BMP.
; ============================================================

#define MyAppName      "Cats Mediaplayer"
#define MyAppVersion   "0.1.3"
#define MyAppTag       "alpha"
#define MyAppPublisher "Darks Cat Studios"
#define MyAppExeName   "CatsMediaplayerWeb.exe"

; Variante oscura: iscc /DDARK=1 CatsMediaplayer.iss
#ifndef DARK
  #define DARK 0
#endif

[Setup]
AppId={{1630A089-6A7F-412D-B379-B040732128F5}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion} {#MyAppTag}
AppPublisher={#MyAppPublisher}
VersionInfoVersion=0.1.2.0
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription={#MyAppName} {#MyAppVersion} {#MyAppTag} — Instalador
VersionInfoProductName={#MyAppName}
VersionInfoProductVersion=0.1.2.0
VersionInfoTextVersion={#MyAppVersion} {#MyAppTag}

; Instalación por usuario: sin UAC y sin pedir permisos de administrador.
DefaultDirName={localappdata}\Programs\Cats Mediaplayer
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
AllowNoIcons=yes
PrivilegesRequired=lowest

OutputDir=.
#if DARK
OutputBaseFilename=CatsMediaplayer-Setup-{#MyAppVersion}-{#MyAppTag}-oscuro
#else
OutputBaseFilename=CatsMediaplayer-Setup-{#MyAppVersion}-{#MyAppTag}
#endif
SetupIconFile=payload\assets\icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} {#MyAppVersion} {#MyAppTag}

Compression=lzma2/max
SolidCompression=yes
InternalCompressLevel=max
LZMAUseSeparateProcess=yes

#if DARK
; 'dark' activa el estilo oscuro integrado de Inno (texto claro, controles
; oscuros) y WizardBackColor pone el fondo exacto de la app.
WizardStyle=modern dark hidebevels
WizardBackColor=$0A0612
WizardImageBackColor=$0A0612
WizardBackImageFile=wizard-back.bmp
#else
WizardStyle=modern
#endif
WizardImageFile=wizard-large.bmp
#if DARK
WizardSmallImageFile=wizard-small.bmp
#else
WizardSmallImageFile=wizard-small-claro.bmp
#endif
ShowLanguageDialog=no
DisableWelcomePage=yes

ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

CloseApplications=yes
RestartApplications=no
SetupLogging=yes

[Languages]
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"

[Tasks]
Name: "desktopicon"; Description: "Crear un acceso directo en el escritorio"; GroupDescription: "Accesos directos:"; Flags: checkedonce

[Files]
Source: "payload\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
; Arte de la portada propia: se extrae a {tmp} y se carga desde [Code]
Source: "welcome-banner.bmp"; Flags: dontcopy
Source: "btn-instalar.bmp";    Flags: dontcopy
Source: "btn-instalar-claro.bmp"; Flags: dontcopy

[Icons]
Name: "{group}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\assets\icon.ico"; Comment: "Reproductor multimedia"
Name: "{group}\Desinstalar {#MyAppName}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; IconFilename: "{app}\assets\icon.ico"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "Ejecutar {#MyAppName}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
; Los datos de usuario (biblioteca, listas, ajustes) viven en
; %LOCALAPPDATA%\CatsMediaplayerWeb\userdata y se conservan al desinstalar.
Type: filesandordirs; Name: "{app}"

[Code]
var
  PaginaBienvenida: TWizardPage;

procedure CargarBmp(Img: TBitmapImage; const Nombre: String);
begin
  ExtractTemporaryFile(Nombre);
  Img.Bitmap.LoadFromFile(ExpandConstant('{tmp}\' + Nombre));
end;

function CrearTexto(Parent: TWinControl; X, Y, Ancho, Alto: Integer;
  const Texto: String; Tam: Integer; Color: TColor; Negrita: Boolean): TNewStaticText;
var
  L: TNewStaticText;
begin
  L := TNewStaticText.Create(WizardForm);
  L.Parent := Parent;
  L.SetBounds(X, Y, Ancho, Alto);
  L.AutoSize := False;
  L.WordWrap := False;
  L.Caption := Texto;
  L.Font.Name := 'Segoe UI';
  L.Font.Size := Tam;
  L.Font.Color := Color;
  if Negrita then L.Font.Style := [fsBold];
  Result := L;
end;

procedure ClicInstalar(Sender: TObject);
begin
  WizardForm.NextButton.OnClick(WizardForm.NextButton);
end;

procedure CrearPortada();
var
  Banner, BtnInstalar: TBitmapImage;
  ColorTexto, ColorPunto: TColor;
begin
#if DARK
  ColorTexto := clWhite;
  ColorPunto := $00A38B7B;
#else
  ColorTexto := $00281A40;
  ColorPunto := $00724A5A;
#endif
  PaginaBienvenida := CreateCustomPage(wpWelcome, 'Bienvenido',
    'Instala Cats Mediaplayer en tu equipo.');

  Banner := TBitmapImage.Create(WizardForm);
  Banner.Parent := PaginaBienvenida.Surface;
  Banner.SetBounds(0, 0, 540, 94);
  Banner.Stretch := True;
  CargarBmp(Banner, 'welcome-banner.bmp');

  CrearTexto(PaginaBienvenida.Surface, 0, 104, 540, 20,
    'Reproductor multimedia para Windows', 11, ColorTexto, False);

  CrearTexto(PaginaBienvenida.Surface, 0, 134, 540, 18,
    '·  Música en alta calidad con WASAPI', 9, ColorPunto, False);
  CrearTexto(PaginaBienvenida.Surface, 0, 154, 540, 18,
    '·  Vídeo con libmpv y aceleración por hardware', 9, ColorPunto, False);
  CrearTexto(PaginaBienvenida.Surface, 0, 174, 540, 18,
    '·  Radio online con emisoras favoritas', 9, ColorPunto, False);
  CrearTexto(PaginaBienvenida.Surface, 0, 194, 540, 18,
    '·  Biblioteca, listas y ecualizador de 10 bandas', 9, ColorPunto, False);

  BtnInstalar := TBitmapImage.Create(WizardForm);
  BtnInstalar.Parent := PaginaBienvenida.Surface;
  BtnInstalar.SetBounds(0, 238, 200, 44);
  BtnInstalar.Cursor := crHand;
  BtnInstalar.OnClick := @ClicInstalar;
#if DARK
  CargarBmp(BtnInstalar, 'btn-instalar.bmp');
#else
  CargarBmp(BtnInstalar, 'btn-instalar-claro.bmp');
#endif

end;

procedure InitializeWizard();
begin
  WizardForm.Font.Name := 'Segoe UI';
  CrearPortada();
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  { En instalación silenciosa no tocamos la botonera: Setup simula los clics }
  if WizardSilent then Exit;
  { En la portada mandan nuestros botones; en el resto, los estándar }
  WizardForm.NextButton.Visible   := CurPageID <> PaginaBienvenida.ID;
  WizardForm.BackButton.Visible   := (CurPageID <> PaginaBienvenida.ID) and
                                     (CurPageID <> wpSelectDir);
  WizardForm.CancelButton.Visible := True;
end;

