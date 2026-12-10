# Cats Mediaplayer

![Versión](https://img.shields.io/badge/versi%C3%B3n-0.1.4%20alpha-8B5CF6?style=flat-square)
![Plataforma](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D6?style=flat-square)
![Licencia](https://img.shields.io/badge/licencia-GPL--3.0-34D399?style=flat-square)

Reproductor multimedia para Windows: **música en alta calidad**, **vídeo con libmpv** y **radio online**. Sin cuentas, sin anuncios, sin suscripciones.

![Interfaz de vinilo](site/assets/shot-vinilo.png)

> **Alpha 0.1.4.** El proyecto está en desarrollo activo: funciona para uso diario, pero puede cambiar y aún le quedan cosas por pulir. La numeración lo refleja — 0.1.4, no 1.0.

---

## Características

- **Audio nativo.** Salida por WASAPI en modo exclusivo, hasta 32 bits, sin pasar por el mezclador de Windows. Ecualizador de 10 bandas implementado en el motor, no en el navegador.
- **Vídeo con libmpv.** MKV, HEVC, AV1 y prácticamente cualquier contenedor. Subtítulos `.srt`/`.ass`, selección de pistas y filtros CRT, VHS, plasma y LCD.
- **Radio online.** Más de 45.000 emisoras por género y país, favoritas persistentes y el título de la canción en directo (ICY).
- **Tres interfaces.** Simple para el día a día, Vinilo para escuchar con calma y Técnica con metadatos, espectro y datos del archivo.
- **Biblioteca y listas.** Escaneo de carpetas, álbumes, artistas, géneros, listas de reproducción y editor de etiquetas con carátula.

## Instalación

Descarga el instalador desde [Releases](../../releases):

| Variante | Cuándo usarla |
|---|---|
| `CatsMediaplayer-Setup-0.1.4-alpha-oscuro.exe` | Windows en modo oscuro (recomendada) |
| `CatsMediaplayer-Setup-0.1.4-alpha.exe` | Windows en modo claro |

- Instalación **por usuario**, sin permisos de administrador.
- Se instala en `%LOCALAPPDATA%\Programs\Cats Mediaplayer`.
- Desinstalar **no borra** tu biblioteca, listas ni ajustes.

**Requisitos:** Windows 10 (1809+) o Windows 11, 64 bits, y WebView2 Runtime (incluido en Windows 11).

## Compilar

### Dependencias

- Visual Studio 2022 con las herramientas de C++ y CMake ≥ 3.20.
- [vcpkg](https://github.com/microsoft/vcpkg) con `VCPKG_ROOT` definido.
- Las dependencias de C++ (`taglib`, `wil`, `webview2`, `ffmpeg`) se instalan solas desde `vcpkg.json`.

### libmpv

El proyecto enlaza libmpv desde `third_party/libmpv` y **no se puede compilar sin él**:

```
third_party/libmpv/
├── include/mpv/*.h      → cabeceras de libmpv
├── lib/mpv.lib          → librería de importación
└── bin/libmpv-2.dll     → runtime (incluido vía Git LFS)
```

Si clonas el repositorio, instala Git LFS antes de nada:

```powershell
git lfs install
git clone https://github.com/darkscatstudios/cats-mediaplayer.git
```

Si la DLL no aparece, `git lfs pull`. Sin LFS, `cmake` fallará con *«No se encuentra libmpv-2.dll»*.

### Compilación

```powershell
cmake -B build -S . -A x64 `
      -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"

cmake --build build --config Release
```

El resultado queda en `build\Release\`, con `assets\` y `libmpv-2.dll` copiados al lado del ejecutable.

### Instalador

```powershell
cd dist-setup
.\build-installer.ps1
```

Necesita [Inno Setup 6.7+](https://jrsoftware.org/isinfo.php). Genera las dos variantes en `dist-setup\`.

## Estructura

```
├── src/                  C++ (motor de audio, bridges, UI nativa)
│   ├── main.cpp          Ventana Win32 + WebView2 + router de mensajes
│   ├── AudioEngine.*     WASAPI, ring buffer, EQ, espectro
│   ├── AudioBridge.cpp   Mensajes del WebView, escaneo, etiquetas
│   ├── MediaDecoder.cpp  FFmpeg → PCM
│   ├── MpvBridge.cpp     libmpv sobre HWND hijo
│   └── LibraryScanner.cpp
├── assets/
│   └── index.html        Toda la interfaz (HTML + CSS + JS)
├── resources/app.rc      Icono y versión del ejecutable
├── third_party/libmpv/   libmpv (Git LFS)
├── dist-setup/           Inno Setup + arte del instalador
├── site/                 Web del proyecto (GitHub Pages)
└── CMakeLists.txt
```

## Datos de usuario

Todo se queda en tu equipo:

```
%LOCALAPPDATA%\CatsMediaplayerWeb\userdata\     ajustes y almacenamiento del WebView
%LOCALAPPDATA%\CatsMediaplayerWeb\              caché y perfil
```

La biblioteca y las listas viven en el `localStorage` del WebView; las favoritas de radio, en `catmedia.radioFavs`.

## Web

La página del proyecto está en [`site/`](site/) y se publica con GitHub Pages:

**<https://darkscatstudios.github.io/Cats-mediaplayer/>**

El despliegue lo hace [`.github/workflows/pages.yml`](.github/workflows/pages.yml) en cada push a `main` que toque `site/`.

## Licencia

[GPL-3.0](LICENSE) © 2026 Darks Cat Studios.

Se distribuye junto a **libmpv** (GPLv2+) y **FFmpeg** (LGPL/GPL según build), enlazados dinámicamente. Esos componentes mantienen sus licencias originales y sus textos están en `third_party/`.
