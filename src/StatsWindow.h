#pragma once

#include <windows.h>
#include <string>
#include <functional>

// Panel flotante de estadísticas, hijo de la ventana de vídeo de mpv.
// Como es una HWND hija de m_hwndVideo, se dibuja POR ENCIMA del vídeo
// (mpv pinta en su client area, la HWND hija pinta encima).
//
// - Se puede arrastrar desde la barra de título (WM_NCHITTEST → HTCAPTION).
// - Se puede cerrar con el ✕ de la esquina superior derecha.
// - El texto se actualiza con SetText(), que redibuja el panel.
class StatsWindow {
public:
    // Callback que se llama cuando el usuario mueve el panel (para persistir posición)
    using PositionCallback = std::function<void(int x, int y)>;

    StatsWindow();
    ~StatsWindow();

    bool Create(HWND parentHwndVideo);
    void Destroy();

    void Show(int x, int y);
    void Hide();
    void SetPosition(int x, int y);
    void SetText(const std::wstring& text);

    bool IsVisible() const { return m_visible; }
    int X() const { return m_x; }
    int Y() const { return m_y; }

    void SetPositionCallback(PositionCallback cb) { m_posCb = std::move(cb); }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static void RegisterClassOnce();

    HWND m_hwnd = nullptr;
    HWND m_parent = nullptr;
    std::wstring m_text;
    std::wstring m_titulo = L"Estadisticas";
    bool m_visible = false;
    int m_x = 16, m_y = 16;

    // Estado de drag manual (por si WM_NCHITTEST no es suficiente)
    bool m_dragging = false;
    POINT m_dragOffset = {0, 0};

    PositionCallback m_posCb;

    HFONT m_fontTitle = nullptr;
    HFONT m_fontBody = nullptr;

    static constexpr int kWidth = 320;
    static constexpr int kHeight = 260;
    static constexpr int kTitleBar = 28;
    static constexpr int kCloseBtnSize = 20;
    static constexpr int kPadding = 10;
};