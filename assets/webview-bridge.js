(function() {
    'use strict';

    // Este archivo se carga DESPUÉS del script principal de index.html, así que
    // cualquier window.xxx que defina aquí SOBRESCRIBE al de index.html.
    // Antes redefinía cargarArchivoNativo, cargarSubtitulosNativos, abrirVideoLocal
    // y abrirSubs apuntando a un <video id="video"> que ya no existe, con lo que
    // los vídeos abiertos desde el diálogo nativo nunca llegaban a mpv.
    // Ahora solo expone el flag de entorno y un pequeño helper de mensajes.

    const esAppNativa = typeof window.chrome !== 'undefined' &&
                        typeof window.chrome.webview !== 'undefined';
    window.esAppNativa = esAppNativa;

    if (!esAppNativa) {
        console.log('[bridge] Modo navegador, sin IPC nativo');
        return;
    }

    const API = window.chrome.webview;

    function enviarMensaje(accion, datos) {
        API.postMessage(JSON.stringify(Object.assign({ accion }, datos || {})));
    }

    window.bridge = {
        cerrar: () => enviarMensaje('cerrar'),
        minimizar: () => enviarMensaje('minimizar'),
        abrirArchivo: () => enviarMensaje('abrirArchivo'),
        abrirSubtitulos: () => enviarMensaje('abrirSubtitulos'),
    };

    console.log('[bridge] Listo (WebView2)');
})();
