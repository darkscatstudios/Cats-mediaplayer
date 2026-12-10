#include "StatsWindow.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

// Colores (BGR en GDI)
static const COLORREF kBg      = RGB(18, 10, 30);
static const COLORREF kBorder  = RGB(139, 92, 246);   // violeta
static const COLORREF kTitle   = RGB(167, 139, 250);
static const COLORREF kText    = RGB(236, 230, 245);
static const COLORREF kTextDim = RGB(139, 123, 163);
static const COLORREF kClose   = RGB(244, 114, 182);

static const wchar_t* kClass = L"CatsStatsWindowClass";

StatsWindow::StatsWindow() = default;
StatsWindow::~StatsWindow() { Destroy(); }

void StatsWindow::RegisterClassOnce() {
    static bool done = false;
    if (done) return;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &StatsWindow::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;   // pintamos en WM_PAINT
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    done = true;
}

bool StatsWindow::Create(HWND parentHwndVideo) {
    if (m_hwnd) return true;
    if (!parentHwndVideo) return false;
    m_parent = parentHwndVideo;

    RegisterClassOnce();

    DWORD style = WS_CHILD | WS_CLIPSIBLINGS;
    DWORD exStyle = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;

    m_hwnd = CreateWindowExW(
        exStyle, kClass, L"",
        style,
        0, 0, kWidth, kHeight,
        parentHwndVideo, nullptr,
        GetModuleHandleW(nullptr), this);
    if (!m_hwnd) return false;

    // Sin WS_EX_LAYERED: fondo sólido oscuro (el color kBg ya es #120A1E)
    // Si quieres transparencia más adelante se hace con UpdateLayeredWindow.

    // Fuentes
    m_fontTitle = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    m_fontBody  = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    return true;
}

void StatsWindow::Destroy() {
    if (m_fontTitle) { DeleteObject(m_fontTitle); m_fontTitle = nullptr; }
    if (m_fontBody)  { DeleteObject(m_fontBody);  m_fontBody = nullptr; }

    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    m_visible = false;
}

void StatsWindow::Show(int x, int y) {
    if (!m_hwnd) {
        OutputDebugStringW(L"[StatsWindow] Show SIN hwnd\n");
        return;
    }
    m_x = x; m_y = y;

    HWND parent = GetParent(m_hwnd);
    RECT rcParent = {};
    if (parent) GetClientRect(parent, &rcParent);

    OutputDebugStringW((L"[StatsWindow] Show x=" + std::to_wstring(x) +
                        L" y=" + std::to_wstring(y) +
                        L" parent=" + std::to_wstring(reinterpret_cast<intptr_t>(parent)) +
                        L" parentSize=" + std::to_wstring(rcParent.right) + L"x" +
                        std::to_wstring(rcParent.bottom) + L"\n").c_str());

    SetWindowPos(m_hwnd, HWND_TOP, x, y, kWidth, kHeight,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);

    // Forzar repintado inmediato
    InvalidateRect(m_hwnd, nullptr, TRUE);
    UpdateWindow(m_hwnd);
    m_visible = true;

    OutputDebugStringW(L"[StatsWindow] SetWindowPos ejecutado\n");
}

void StatsWindow::Hide() {
    if (!m_hwnd) return;
    ShowWindow(m_hwnd, SW_HIDE);
    m_visible = false;
}

void StatsWindow::SetPosition(int x, int y) {
    m_x = x; m_y = y;
    if (m_hwnd && m_visible) {
        SetWindowPos(m_hwnd, HWND_TOP, x, y, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void StatsWindow::SetText(const std::wstring& text) {
    if (m_text == text) return;
    m_text = text;
    if (m_hwnd && m_visible) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

LRESULT CALLBACK StatsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // Recuperar el puntero a la instancia
    StatsWindow* self = reinterpret_cast<StatsWindow*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    switch (msg) {

        case WM_NCHITTEST: {
            // Ya no devolvemos HTCAPTION: el drag lo gestionamos manualmente abajo
            // (WM_LBUTTONDOWN + WM_MOUSEMOVE). HTCAPTION no funciona bien en child windows.
            return HTCLIENT;
        }

        case WM_SETCURSOR: {
            if (LOWORD(lp) == HTCLIENT) {
                POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
                RECT rc; GetClientRect(hwnd, &rc);
                bool inTitle = pt.y >= 0 && pt.y < kTitleBar;
                bool inClose = pt.x >= rc.right - kPadding - kCloseBtnSize &&
                               pt.x <= rc.right - kPadding &&
                               pt.y >= kPadding &&
                               pt.y <= kPadding + kCloseBtnSize;
                if (inTitle && !inClose) SetCursor(LoadCursor(nullptr, IDC_SIZEALL));
                else                     SetCursor(LoadCursor(nullptr, IDC_ARROW));
                return TRUE;
            }
            break;
        }

        case WM_LBUTTONDOWN: {
            if (!self) break;
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            RECT rc; GetClientRect(hwnd, &rc);

            // Botón cerrar
            int closeLeft = rc.right - kPadding - kCloseBtnSize;
            if (pt.x >= closeLeft && pt.y >= kPadding &&
                pt.x <= rc.right - kPadding && pt.y <= kPadding + kCloseBtnSize) {
                self->Hide();
                return 0;
            }

            // Zona de la barra de título → iniciar drag manual
            if (pt.y >= 0 && pt.y < kTitleBar) {
                self->m_dragging = true;
                self->m_dragOffset = pt;
                SetCapture(hwnd);
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!self || !self->m_dragging) break;

            // Con SetCapture las coordenadas pueden ser negativas: leerlas con signo
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            // Convertir a coordenadas del padre
            POINT parentPt = pt;
            ClientToScreen(hwnd, &parentPt);
            HWND parent = GetParent(hwnd);
            if (parent) ScreenToClient(parent, &parentPt);

            int newX = parentPt.x - self->m_dragOffset.x;
            int newY = parentPt.y - self->m_dragOffset.y;

            // Clamp dentro del padre
            RECT rcParent = {};
            if (parent) GetClientRect(parent, &rcParent);
            if (newX + kWidth > rcParent.right)   newX = rcParent.right - kWidth;
            if (newY + kHeight > rcParent.bottom) newY = rcParent.bottom - kHeight;
            if (newX < 0) newX = 0;
            if (newY < 0) newY = 0;

            self->m_x = newX;
            self->m_y = newY;
            SetWindowPos(hwnd, nullptr, newX, newY, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        case WM_LBUTTONUP: {
            if (!self || !self->m_dragging) break;
            self->m_dragging = false;
            ReleaseCapture();
            if (self->m_posCb) self->m_posCb(self->m_x, self->m_y);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;   // sin parpadeo, todo se pinta en WM_PAINT

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT rc; GetClientRect(hwnd, &rc);

            // Fondo
            HBRUSH bg = CreateSolidBrush(kBg);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            // Borde morado (1px dentro)
            HPEN pen = CreatePen(PS_SOLID, 1, kBorder);
            HPEN oldPen = (HPEN)SelectObject(hdc, pen);
            HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, 0, 0, rc.right, rc.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            // Línea bajo la barra de título
            HPEN sep = CreatePen(PS_SOLID, 1, kBorder);
            oldPen = (HPEN)SelectObject(hdc, sep);
            MoveToEx(hdc, 1, kTitleBar, nullptr);
            LineTo(hdc, rc.right - 1, kTitleBar);
            SelectObject(hdc, oldPen);
            DeleteObject(sep);

            SetBkMode(hdc, TRANSPARENT);

            // Título
            if (self && self->m_fontTitle) SelectObject(hdc, self->m_fontTitle);
            SetTextColor(hdc, kTitle);
            RECT rt = { kPadding, 0, rc.right - kPadding - kCloseBtnSize - 6, kTitleBar };
            DrawTextW(hdc, L"\U0001F4CA  Estadisticas", -1, &rt,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            // Botón cerrar (✕)
            SetTextColor(hdc, kClose);
            RECT rClose = { rc.right - kPadding - kCloseBtnSize, kPadding,
                            rc.right - kPadding, kPadding + kCloseBtnSize };
            DrawTextW(hdc, L"\u2715", -1, &rClose,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            // Cuerpo (texto multilínea)
            if (self && self->m_fontBody) SelectObject(hdc, self->m_fontBody);
            SetTextColor(hdc, kText);
            RECT rBody = { kPadding, kTitleBar + kPadding,
                           rc.right - kPadding, rc.bottom - kPadding };
            if (self) {
                DrawTextW(hdc, self->m_text.c_str(), -1, &rBody,
                          DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            }

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DESTROY:
            // No hacemos PostQuitMessage: es una hija, no la ventana principal.
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}