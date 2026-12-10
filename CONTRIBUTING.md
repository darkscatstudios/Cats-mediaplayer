# Contribuir

Gracias por el interés. El proyecto está en **alpha**, así que lo más útil ahora
mismo es reportar fallos con detalle.

## Reportar un fallo

Abre un *issue* con:

- Qué esperabas que pasara y qué pasó.
- Pasos para reproducirlo (si es con un archivo concreto, di el formato y el
  códec, no hace falta que lo adjuntes).
- Versión: la del instalador o `Ayuda → Acerca de` en la app.
- Sistema: versión de Windows y si tienes WebView2 actualizado.

Si la app se cierra sola, activa **DebugView** antes de reproducir el fallo y
adjunta las últimas líneas: los mensajes de los motores van ahí.

## Enviar código

1. Abre un *issue* antes de un cambio grande, para no trabajar dos veces lo mismo.
2. Ramas: `fix/…`, `feat/…`, `docs/…`.
3. Comprueba que compila antes de abrir el PR:

   ```powershell
   cmake --build build --config Release
   ```

4. En la interfaz (`assets/index.html`) mantén el escapado: cualquier nombre de
   archivo o metadato que vaya a `innerHTML` pasa por `libEscHtml`/`vlEscHtml`.

## Estilo

- **C++**: estándar 17, `snake_case` en utilidades, nombres de dominio en
  español (`cancion`, `carpeta`, `reproduciendo`) para casar con la UI.
- **Comentarios**: solo donde explican *por qué*, no *qué*. Si un bloque existe
  por un fallo concreto, dilo.
- **HTML/CSS**: sin frameworks ni dependencias externas; la interfaz se sirve
  desde `file://` y no puede depender de la red.

## No entra en el proyecto

- Integración con Spotify (no permite reproducir su catálogo en terceros).
- Captura de audio de otros reproductores.
- Cualquier cosa que rompa la instalación por usuario sin administrador.
