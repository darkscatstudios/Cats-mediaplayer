Versión de mantenimiento centrada en la radio y en el audio.

## Cambios

- **La radio se detiene al salir.** Antes seguía sonando al volver a la biblioteca,
  al cambiar a vídeo o al pulsar atrás. Ahora se para en los tres casos.
- **Cambio de dispositivo de audio en caliente.** Conectar unos auriculares o
  cambiar la salida del sistema ya no obliga a cerrar y abrir la app: el motor lo
  detecta en un par de segundos y mueve el stream al dispositivo nuevo. Si has
  fijado un dispositivo concreto en Ajustes, se respeta esa elección.
- **La radio dice cuántas emisoras hay.** El contador muestra «60 de 136» cuando
  hay un filtro de país activo, y aparece un botón **Cargar más emisoras** al
  final de la lista.
- **Nueva barra de emisora.** Pasa a ser una tarjeta con el lenguaje de la
  interfaz técnica: carátula con el favicon de la emisora, nombre y datos, el
  título de la canción en directo en su propia línea, y controles redondos con el
  botón de pausa destacado.

## Descarga

| Archivo | Cuándo usarlo |
|---|---|
| `CatsMediaplayer-Setup-0.1.3-alpha-oscuro.exe` | Windows en modo oscuro (recomendada) |
| `CatsMediaplayer-Setup-0.1.3-alpha.exe` | Windows en modo claro |

Instalación por usuario, sin permisos de administrador. Desinstalar no borra tu
biblioteca, tus listas ni tus ajustes.

**Requisitos:** Windows 10 (1809+) o Windows 11, 64 bits. WebView2 Runtime viene
incluido en Windows 11.

## Aviso

El instalador no está firmado con un certificado de código, así que Windows
SmartScreen puede avisar la primera vez: «Más información» → «Ejecutar de todas
formas».

Licencia GPL-3.0.
