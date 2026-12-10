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

## Publicarlo en GitHub Pages

El workflow `.github/workflows/pages.yml` ya está incluido.

1. Crea el repositorio y sube el proyecto:

   ```powershell
   git init
   git add .
   git commit -m "Cats Mediaplayer 0.1.2 alpha"
   git branch -M main
   git remote add origin https://github.com/TU_USUARIO/cats-mediaplayer.git
   git push -u origin main
   ```

2. En GitHub: **Settings → Pages → Build and deployment → Source: GitHub Actions**.

3. Cada push a `main` que toque `site/` publica la web automáticamente en
   `https://TU_USUARIO.github.io/cats-mediaplayer/`.

## Antes de publicar

Hay tres enlaces de relleno apuntando a `https://github.com/`. Cámbialos por los
reales:

- Botón «Código fuente» del bloque de versión.
- Icono de GitHub de la cabecera.
- Enlace del pie.

Y cuando haya release, que el botón «Descargar instalador» apunte al `.exe`:

```
https://github.com/TU_USUARIO/cats-mediaplayer/releases/latest/download/CatsMediaplayer-Setup-0.1.2-alpha-oscuro.exe
```

## Actualizar la versión

Tres sitios, todos en `index.html`:

1. `<meta name="description">` — si cambia el texto.
2. El chip `ALPHA 0.1.2` del hero.
3. El bloque `.release` (`0.1.2` y la fecha).

Recuerda regenerar las capturas si la interfaz cambia.
