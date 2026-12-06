#include "preview/PreviewWindow.h"

#include "diagnostics/Logger.h"

#include <format>
#include <utility>

namespace frameforge {

namespace {

constexpr const wchar_t* kWindowClassName = L"FrameForgePreviewWindow";

// Registered once on the UI thread.
bool EnsureWindowClass() {
    static bool registered = false;
    if (registered) return true;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = PreviewWindow::WndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kWindowClassName;

    if (!RegisterClassExW(&wc)) {
        DWORD error = GetLastError();
        if (error != ERROR_CLASS_ALREADY_EXISTS) {
            Logger::Global().Error("PreviewWindow",
                std::format("RegisterClassExW failed (error {})", error));
            return false;
        }
    }

    registered = true;
    return true;
}

} // anonymous namespace

// Window procedure installed by RegisterClassExW.
LRESULT CALLBACK PreviewWindow::WndProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {

    PreviewWindow* self = reinterpret_cast<PreviewWindow*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (self && self->m_messageCallback) {
        LRESULT result = 0;
        if (self->m_messageCallback(hwnd, message, wParam, lParam, result)) {
            return result;
        }
    }

    switch (message) {
    case WM_NCCREATE: {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<PreviewWindow*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(self));
        break;
    }
    case WM_SIZE:
        if (self && self->m_resizeCallback &&
            wParam != SIZE_MINIMIZED) {
            self->m_resizeCallback(
                static_cast<UINT>(LOWORD(lParam)),
                static_cast<UINT>(HIWORD(lParam)));
        }
        return 0;
    case WM_ERASEBKGND:
        return 1; // rendering is handled by D3D11
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_DESTROY:
        if (self) {
            self->m_hwnd = nullptr;
            if (self->m_postQuitMessageOnDestroy) PostQuitMessage(0);
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

PreviewWindow::~PreviewWindow() {
    Close();
}

HRESULT PreviewWindow::Create(
    const wchar_t* title, int clientWidth, int clientHeight) {

    if (m_hwnd) return S_OK;

    if (!EnsureWindowClass()) {
        return E_FAIL;
    }

    RECT rect{ 0, 0, clientWidth, clientHeight };
    const DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&rect, style, FALSE);
    const int windowWidth  = rect.right - rect.left;
    const int windowHeight = rect.bottom - rect.top;

    // Center on the primary monitor.
    const int screenWidth  = GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
    const int x = (screenWidth - windowWidth) / 2;
    const int y = (screenHeight - windowHeight) / 2;

    HWND hwnd = CreateWindowExW(
        0,
        kWindowClassName,
        title ? title : L"FrameForge Preview",
        style,
        x, y, windowWidth, windowHeight,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);

    if (!hwnd) {
        Logger::Global().Error("PreviewWindow",
            std::format("CreateWindowExW failed (error {})", GetLastError()));
        return HRESULT_FROM_WIN32(GetLastError());
    }

    m_hwnd = hwnd;
    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);

    Logger::Global().Info("PreviewWindow",
        std::format("Preview window created ({}x{} client)", clientWidth,
            clientHeight));
    return S_OK;
}

HRESULT PreviewWindow::CreateFullscreen(const wchar_t* title, const RECT& bounds) {
    if (m_hwnd) return S_OK;
    if (!EnsureWindowClass()) return E_FAIL;

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kWindowClassName,
        title ? title : L"FrameForge - Tela cheia",
        WS_POPUP,
        bounds.left, bounds.top,
        bounds.right - bounds.left, bounds.bottom - bounds.top,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd) {
        Logger::Global().Error("PreviewWindow",
            std::format("CreateWindowExW fullscreen failed (error {})", GetLastError()));
        return HRESULT_FROM_WIN32(GetLastError());
    }

    m_hwnd = hwnd;
    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);
    return S_OK;
}

void PreviewWindow::SetResizeCallback(ResizeCallback callback) {
    m_resizeCallback = std::move(callback);
}

void PreviewWindow::SetMessageCallback(MessageCallback callback) {
    m_messageCallback = std::move(callback);
}

void PreviewWindow::SetTitle(const wchar_t* title) {
    if (m_hwnd && title) {
        SetWindowTextW(m_hwnd, title);
    }
}

bool PreviewWindow::PumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            m_hwnd = nullptr;
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return m_hwnd != nullptr;
}

void PreviewWindow::Close() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;

        // Drain the WM_QUIT generated by WM_DESTROY.
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

} // namespace frameforge
