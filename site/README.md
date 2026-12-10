# Web de Cats Mediaplayer

Sitio estático de una sola página. No necesita build: HTML, CSS e imágenes.

```
site/
├── index.html
└── assets/
    ├── site.css
    ├── logo.svg
    ├── icon.ico
    ├── shot-vinilo.png
    ├── shot-simple.png
    ├── shot-tecnica.png
    └── shot-radio.png
```

## Probarlo en local

Abre `index.html` en el navegador, o levanta un servidor estático:

```powershell
cd site
python -m http.server 8080
```

## Publicarlo

Repo: <https://github.com/darkscatstudios/cats-mediaplayer>
Web: <https://darkscatstudios.github.io/Cats-mediaplayer/>

El workflow `.github/workflows/pages.yml` ya está incluido.

1. Crea el repositorio vacío en GitHub (**sin** README ni .gitignore).
2. Sube el proyecto:

   ```powershell
   git remote add origin https://github.com/darkscatstudios/cats-mediaplayer.git
   git push -u origin main
   ```

3. En GitHub: **Settings → Pages → Build and deployment → Source: GitHub Actions**.

4. El workflow corre solo y publica en
   `https://darkscatstudios.github.io/Cats-mediaplayer/`.

## Enlaces ya configurados

Todos apuntan a `darkscatstudios/cats-mediaplayer`:

| Elemento | Destino |
|---|---|
| Icono de GitHub (cabecera) | Repositorio |
| «Código fuente» | Repositorio |
| «Descargar instalador» | `/releases` |
| Enlace del pie | Repositorio |

Cuando exista la primera release, se puede cambiar el botón de descarga por el
archivo directo:

```
https://github.com/darkscatstudios/cats-mediaplayer/releases/latest/download/CatsMediaplayer-Setup-0.1.3-alpha-oscuro.exe
```

Así no hay que tocarlo en cada versión: `latest/download` siempre sirve la última.

## Actualizar la versión

Tres sitios, todos en `index.html`:

1. El chip `ALPHA 0.1.3` del hero.
2. El bloque `.release` (`0.1.3` y la fecha).
3. El nombre del archivo del instalador, si cambia.

Recuerda regenerar las capturas si la interfaz cambia.
