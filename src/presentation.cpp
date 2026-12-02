#include "presentation.hpp"
#include "screen_transform.hpp"

#include <algorithm>
#include <commctrl.h>
#include <cstring>
#include <d3dcompiler.h>
#include <cstdio>
#include <dxgi1_5.h>

using Microsoft::WRL::ComPtr;

namespace {

void report_nis_fallback(const char* stage, HRESULT hr) noexcept {
    char message[160] = {};
    std::snprintf(message, sizeof(message),
        "NVIDIA Image Scaling %s failed (0x%08lX); using PresentSharp.\n",
        stage, static_cast<unsigned long>(hr));
    OutputDebugStringA(message);
}

HRESULT size_window_to_monitor(HWND window, RECT& output_rect) noexcept {
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (!monitor) return E_FAIL;
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    RECT previous_rect = {};
    if (!GetMonitorInfoW(monitor, &info)) return HRESULT_FROM_WIN32(GetLastError());
    if (!GetWindowRect(window, &previous_rect)) return HRESULT_FROM_WIN32(GetLastError());

    SetLastError(ERROR_SUCCESS);
    const LONG_PTR previous_style = GetWindowLongPtrW(window, GWL_STYLE);
    DWORD error = GetLastError();
    if (!previous_style && error != ERROR_SUCCESS) return HRESULT_FROM_WIN32(error);
    if (previous_style & WS_CHILD) return E_INVALIDARG;

    const LONG_PTR borderless_style = (previous_style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) | WS_POPUP;
    SetLastError(ERROR_SUCCESS);
    const LONG_PTR replaced_style = SetWindowLongPtrW(window, GWL_STYLE, borderless_style);
    error = GetLastError();
    if (!replaced_style && error != ERROR_SUCCESS) return HRESULT_FROM_WIN32(error);

    const int width = info.rcMonitor.right - info.rcMonitor.left;
    const int height = info.rcMonitor.bottom - info.rcMonitor.top;
    if (!SetWindowPos(window, nullptr, info.rcMonitor.left, info.rcMonitor.top, width, height,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED)) {
        error = GetLastError();
        SetWindowLongPtrW(window, GWL_STYLE, previous_style);
        SetWindowPos(window, nullptr, previous_rect.left, previous_rect.top,
            previous_rect.right - previous_rect.left, previous_rect.bottom - previous_rect.top,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        return HRESULT_FROM_WIN32(error);
    }

    RECT client = {};
    SetLastError(ERROR_SUCCESS);
    const BOOL got_client = GetClientRect(window, &client);
    error = GetLastError();
    if (!got_client || client.right - client.left != width || client.bottom - client.top != height) {
        SetWindowLongPtrW(window, GWL_STYLE, previous_style);
        SetWindowPos(window, nullptr, previous_rect.left, previous_rect.top,
            previous_rect.right - previous_rect.left, previous_rect.bottom - previous_rect.top,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        return error == ERROR_SUCCESS ? E_FAIL : HRESULT_FROM_WIN32(error);
    }
    output_rect = info.rcMonitor;
    return S_OK;
}

HRESULT get_window_value(HWND window, int index, LONG_PTR& value) noexcept {
    SetLastError(ERROR_SUCCESS);
    value = GetWindowLongPtrW(window, index);
    const DWORD error = GetLastError();
    return value || error == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(error);
}

void restore_window(HWND window, LONG_PTR style, LONG_PTR extended_style, const RECT& rect) noexcept {
    SetWindowLongPtrW(window, GWL_STYLE, style);
    SetWindowLongPtrW(window, GWL_EXSTYLE, extended_style);
    SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

// Window frame bits owned by windowed presentation. The game strips caption and frame bits on every mode
// change; only these bits are restored, so system state such as WS_MAXIMIZE or WS_VISIBLE is untouched.
constexpr LONG_PTR windowed_frame_bits = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX |
    WS_MAXIMIZEBOX | WS_POPUP;
constexpr LONG_PTR windowed_frame_style = WS_OVERLAPPEDWINDOW;
constexpr LONG minimum_windowed_client_width = 320;
constexpr LONG minimum_windowed_client_height = 240;

HRESULT window_frame_size(HWND window, LONG_PTR style, LONG_PTR extended_style, SIZE& frame) noexcept {
    RECT rect{0, 0, 0, 0};
    if (!AdjustWindowRectEx(&rect, static_cast<DWORD>(style), GetMenu(window) != nullptr,
        static_cast<DWORD>(extended_style))) {
        const DWORD error = GetLastError();
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    frame = {rect.right - rect.left, rect.bottom - rect.top};
    return S_OK;
}

}

namespace sgl {

SIZE fit_windowed_client(UINT render_width, UINT render_height, LONG available_width, LONG available_height) noexcept {
    if (!render_width || !render_height || available_width <= 0 || available_height <= 0) return {0, 0};
    if (render_width <= static_cast<UINT>(available_width) && render_height <= static_cast<UINT>(available_height))
        return {static_cast<LONG>(render_width), static_cast<LONG>(render_height)};
    const auto width = static_cast<long long>(render_width), height = static_cast<long long>(render_height);
    if (static_cast<long long>(available_width) * height <= static_cast<long long>(available_height) * width)
        return {available_width, std::max<LONG>(1, static_cast<LONG>(available_width * height / width))};
    return {std::max<LONG>(1, static_cast<LONG>(available_height * width / height)), available_height};
}

}

namespace {

// Gives the window a normal resizable frame whose client shows the render size, or the largest
// aspect-correct size that fits the monitor work area. keep_position preserves the current top-left
// corner (clamped into the work area); otherwise the window is centered.
HRESULT place_windowed_window(HWND window, UINT render_width, UINT render_height, bool keep_position) noexcept {
    if (render_width > LONG_MAX || render_height > LONG_MAX) return E_INVALIDARG;
    LONG_PTR original_style = 0;
    LONG_PTR extended_style = 0;
    HRESULT hr = get_window_value(window, GWL_STYLE, original_style);
    if (FAILED(hr)) return hr;
    hr = get_window_value(window, GWL_EXSTYLE, extended_style);
    if (FAILED(hr)) return hr;
    if (original_style & WS_CHILD) return E_INVALIDARG;
    RECT prior = {};
    if (!GetWindowRect(window, &prior)) return HRESULT_FROM_WIN32(GetLastError());

    const LONG_PTR style = (original_style & ~windowed_frame_bits & ~static_cast<LONG_PTR>(WS_MAXIMIZE | WS_MINIMIZE)) |
        windowed_frame_style;
    SIZE frame = {};
    hr = window_frame_size(window, style, extended_style, frame);
    if (FAILED(hr)) return hr;
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!monitor) return E_FAIL;
    if (!GetMonitorInfoW(monitor, &info)) return HRESULT_FROM_WIN32(GetLastError());
    const LONG work_width = info.rcWork.right - info.rcWork.left;
    const LONG work_height = info.rcWork.bottom - info.rcWork.top;
    const SIZE client = sgl::fit_windowed_client(render_width, render_height, work_width - frame.cx, work_height - frame.cy);
    if (!client.cx || !client.cy) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    const LONG window_width = client.cx + frame.cx;
    const LONG window_height = client.cy + frame.cy;
    LONG left = info.rcWork.left + (work_width - window_width) / 2;
    LONG top = info.rcWork.top + (work_height - window_height) / 2;
    if (keep_position) {
        left = std::clamp(prior.left, info.rcWork.left, info.rcWork.right - window_width);
        top = std::clamp(prior.top, info.rcWork.top, info.rcWork.bottom - window_height);
    }

    const auto rollback = [&]() noexcept {
        restore_window(window, original_style, extended_style, prior);
    };
    if (style != original_style) {
        SetLastError(ERROR_SUCCESS);
        const LONG_PTR replaced = SetWindowLongPtrW(window, GWL_STYLE, style);
        const DWORD error = GetLastError();
        if (!replaced && error != ERROR_SUCCESS) return HRESULT_FROM_WIN32(error);
    }
    if (!SetWindowPos(window, HWND_NOTOPMOST, left, top, window_width, window_height,
        SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED)) {
        const DWORD error = GetLastError();
        rollback();
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    RECT actual = {};
    if (!GetClientRect(window, &actual)) {
        const DWORD error = GetLastError();
        rollback();
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }
    if (actual.right - actual.left != client.cx || actual.bottom - actual.top != client.cy) {
        rollback();
        return E_FAIL;
    }
    return S_OK;
}
}

namespace sgl {

HRESULT Presentation::initialize_configured(ID3D11Device* device, HWND window, const std::filesystem::path& path, std::string& error) {
    DisplayConfig config{};
    if (!display_config(window, path, config, error)) return E_INVALIDARG;
    if (swap_chain_) return E_INVALIDARG;
    ui_scale_ = config.ui_scale;
    set_active_ui_scale(config.ui_scale);
    const DisplaySize game = game_size_for_display(config.size, config.ui_scale);
    HRESULT hr = initialize(device, window, game.width, game.height, config.mode);
    if (SUCCEEDED(hr) && config.upscaler == Upscaler::Nis) {
        const HRESULT nis_result = nis_scaler_.initialize(device, config.nis_sharpness);
        if (SUCCEEDED(nis_result)) upscaler_ = Upscaler::Nis;
        else report_nis_fallback("initialization", nis_result);
    }
    if (SUCCEEDED(hr)) {
        max_fps_ = config.max_fps;
        vsync_ = config.vsync;
        set_show_fps(config.show_fps);
    }
    if (FAILED(hr)) {
        error = hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) ?
            "The selected windowed resolution does not fit within the monitor work area; choose a lower resolution or borderless mode." :
            "Cannot initialize D3D11 presentation";
    }
    return hr;
}

Presentation::~Presentation() noexcept { close(); }

LRESULT CALLBACK Presentation::window_subclass_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR, DWORD_PTR reference_data) noexcept {
    auto* presentation = reinterpret_cast<Presentation*>(reference_data);
    if (!presentation || window != presentation->window_ || presentation->window_change_in_progress_)
        return DefSubclassProc(window, message, wparam, lparam);

    // Both modes: the game requests HWND_TOPMOST with its fullscreen placement; the window stays a normal window that
    // others can cover.
    if (message == WM_WINDOWPOSCHANGED && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        presentation->window_change_in_progress_ = true;
        SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        presentation->window_change_in_progress_ = false;
    }

    if (presentation->mode_ == DisplayMode::Windowed) {
        constexpr WPARAM mouse_buttons = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2;
        switch (message) {
        case WM_STYLECHANGING:
            // The game strips the caption and frame on every mode change.
            if (wparam == static_cast<WPARAM>(GWL_STYLE) && lparam) {
                auto* style = reinterpret_cast<STYLESTRUCT*>(lparam);
                style->styleNew = static_cast<DWORD>((static_cast<LONG_PTR>(style->styleNew) & ~windowed_frame_bits) |
                    windowed_frame_style);
            }
            break;
        case WM_GETMINMAXINFO:
            if (lparam) {
                SIZE frame = {};
                if (SUCCEEDED(window_frame_size(window, GetWindowLongPtrW(window, GWL_STYLE),
                    GetWindowLongPtrW(window, GWL_EXSTYLE), frame))) {
                    auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
                    limits->ptMinTrackSize.x = minimum_windowed_client_width + frame.cx;
                    limits->ptMinTrackSize.y = minimum_windowed_client_height + frame.cy;
                }
            }
            break;
        case WM_SETCURSOR:
            // The game hides the system cursor and draws its own; show it over the frame and caption.
            if (LOWORD(lparam) == HTCLIENT) {
                for (; presentation->revealed_cursor_count_; --presentation->revealed_cursor_count_) ShowCursor(FALSE);
            } else if (!presentation->revealed_cursor_count_) {
                do ++presentation->revealed_cursor_count_; while (ShowCursor(TRUE) < 0);
            }
            break;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDBLCLK:
        case WM_XBUTTONDBLCLK:
            // Capture only while a button is held, so drags may leave the client and the frame stays usable.
            SetCapture(window);
            break;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
        case WM_XBUTTONUP:
            if (!(wparam & mouse_buttons) && GetCapture() == window) ReleaseCapture();
            break;
        default:
            break;
        }
    } else if (presentation->mode_ == DisplayMode::Borderless && message == WM_ACTIVATEAPP && !wparam) {
        // The game keeps its own capture while it is the foreground window (its menu lists need it); another
        // application taking the foreground gets the mouse back. The game recaptures only once it is in front again
        // (game_window_binding).
        if (GetCapture() == window) ReleaseCapture();
    } else if (presentation->mode_ == DisplayMode::Borderless &&
        message == WM_WINDOWPOSCHANGING && lparam) {
        auto* position = reinterpret_cast<WINDOWPOS*>(lparam);
        if (!(position->flags & SWP_NOMOVE)) {
            position->x = presentation->output_rect_.left;
            position->y = presentation->output_rect_.top;
        }
        if (!(position->flags & SWP_NOSIZE)) {
            position->cx = presentation->output_rect_.right - presentation->output_rect_.left;
            position->cy = presentation->output_rect_.bottom - presentation->output_rect_.top;
        }
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

void Presentation::close() noexcept {
    if (window_subclassed_ && window_ && IsWindow(window_)) {
        RemoveWindowSubclass(window_, window_subclass_proc, reinterpret_cast<UINT_PTR>(this));
    }
    if (mode_ == DisplayMode::Windowed && original_window_state_saved_ && window_ && IsWindow(window_))
        restore_window(window_, original_style_, original_extended_style_, original_window_rect_);
    for (; revealed_cursor_count_; --revealed_cursor_count_) ShowCursor(FALSE);
    window_subclassed_ = false;
    original_window_state_saved_ = false;
    window_ = nullptr;
    output_rect_ = {};
    ComPtr<ID3D11DeviceContext> context;
    if (device_ && swap_chain_) device_->GetImmediateContext(&context);
    if (context) context->OMSetRenderTargets(0, nullptr, nullptr);
    target_.Reset();
    back_buffer_.Reset();
    game_frame_.Reset();
    region_copies_ = {};
    previous_surface_.Reset();
    window_backgrounds_ = {};
    nis_scaler_.reset();
    swap_chain_.Reset();
    if (context) context->Flush();
    device_.Reset();
    render_width_ = render_height_ = output_width_ = output_height_ = 0;
    original_style_ = original_extended_style_ = 0;
    original_window_rect_ = {};
    mode_ = DisplayMode::Borderless;
    window_change_in_progress_ = false;
    max_fps_.reset();
    vsync_ = true;
    allow_tearing_ = false;
    upscaler_ = Upscaler::PresentSharp;
    show_fps_ = 0;
    ui_scale_ = 1;
    fps_overlay_.reset();
}

HRESULT Presentation::initialize(ID3D11Device* device, HWND window, UINT width, UINT height, DisplayMode mode) noexcept {
    if (!device || !window || !IsWindow(window) || !width || !height || swap_chain_) return E_INVALIDARG;
    if (mode != DisplayMode::Windowed && mode != DisplayMode::Borderless) return E_INVALIDARG;
    LONG_PTR original_style = 0, original_extended_style = 0;
    HRESULT hr = get_window_value(window, GWL_STYLE, original_style);
    if (FAILED(hr)) return hr;
    hr = get_window_value(window, GWL_EXSTYLE, original_extended_style);
    if (FAILED(hr)) return hr;
    RECT original_window_rect = {};
    if (!GetWindowRect(window, &original_window_rect)) return HRESULT_FROM_WIN32(GetLastError());

    RECT output_rect = {};
    if (mode == DisplayMode::Borderless) {
        hr = size_window_to_monitor(window, output_rect);
    } else {
        PresentLayout layout;
        if (!PresentLayout::create({PresentView::ScaledSidebar}, {width, height}, ui_scale_, layout)) return E_INVALIDARG;
        hr = place_windowed_window(window, layout.canvas.width, layout.canvas.height, false);
    }
    if (FAILED(hr)) {
        restore_window(window, original_style, original_extended_style, original_window_rect);
        return hr;
    }
    RECT client = {};
    if (!GetClientRect(window, &client)) {
        hr = HRESULT_FROM_WIN32(GetLastError());
        restore_window(window, original_style, original_extended_style, original_window_rect);
        return hr;
    }
    const LONG client_width = client.right - client.left;
    const LONG client_height = client.bottom - client.top;
    if (client_width <= 0 || client_height <= 0) {
        restore_window(window, original_style, original_extended_style, original_window_rect);
        return E_INVALIDARG;
    }
    ComPtr<IDXGIDevice> dxgi_device;
    hr = device->QueryInterface(IID_PPV_ARGS(&dxgi_device));
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    ComPtr<IDXGIAdapter> adapter;
    hr = dxgi_device->GetAdapter(&adapter);
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    ComPtr<IDXGIFactory> factory;
    hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    BOOL tearing_supported = FALSE;
    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory.As(&factory5)) &&
        FAILED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing_supported,
            sizeof(tearing_supported)))) tearing_supported = FALSE;
    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferDesc.Width = static_cast<UINT>(client_width);
    desc.BufferDesc.Height = static_cast<UINT>(client_height);
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = tearing_supported ? 2 : 1;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    desc.SwapEffect = tearing_supported ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
    desc.Flags = tearing_supported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (tearing_supported) {
        hr = factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    }
    ComPtr<IDXGISwapChain> chain;
    hr = factory->CreateSwapChain(device, &desc, &chain);
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    ComPtr<ID3D11Texture2D> back_buffer;
    hr = chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer));
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    ComPtr<ID3D11RenderTargetView> target;
    hr = device->CreateRenderTargetView(back_buffer.Get(), nullptr, &target);
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    window_ = window;
    output_rect_ = output_rect;
    if (!SetWindowSubclass(window_, window_subclass_proc, reinterpret_cast<UINT_PTR>(this),
        reinterpret_cast<DWORD_PTR>(this))) {
        window_ = nullptr;
        output_rect_ = {};
        restore_window(window, original_style, original_extended_style, original_window_rect);
        return E_FAIL;
    }
    window_subclassed_ = true;
    // The game may already have made the window topmost (see window_subclass_proc).
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)
        SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    device_ = device;
    swap_chain_ = chain;
    allow_tearing_ = tearing_supported != FALSE;
    back_buffer_ = back_buffer;
    target_ = target;
    render_width_ = width;
    render_height_ = height;
    output_width_ = static_cast<UINT>(client_width);
    output_height_ = static_cast<UINT>(client_height);
    original_style_ = original_style;
    original_extended_style_ = original_extended_style;
    original_window_rect_ = original_window_rect;
    original_window_state_saved_ = true;
    mode_ = mode;
    return S_OK;
}

HRESULT Presentation::set_render_size(UINT width, UINT height) noexcept {
    if (!swap_chain_ || !is_supported_game_size({width, height}, ui_scale_)) return E_INVALIDARG;
    if (mode_ == DisplayMode::Windowed) {
        // A user-maximized or minimized window keeps its state; the frame is scaled into it.
        if (!IsIconic(window_) && !IsZoomed(window_)) {
            PresentLayout layout;
            if (!PresentLayout::create({PresentView::ScaledSidebar}, {width, height}, ui_scale_, layout))
                return E_INVALIDARG;
            window_change_in_progress_ = true;
            const HRESULT placed = place_windowed_window(window_, layout.canvas.width, layout.canvas.height, true);
            window_change_in_progress_ = false;
            if (FAILED(placed)) return placed;
        }
        const HRESULT synced = sync_windowed_buffers();
        if (FAILED(synced)) return synced;
    }
    render_width_ = width;
    render_height_ = height;
    return S_OK;
}

HRESULT Presentation::create_back_buffer() noexcept {
    if (!device_ || !swap_chain_) return E_UNEXPECTED;
    ComPtr<ID3D11Texture2D> back_buffer;
    HRESULT hr = swap_chain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer));
    if (FAILED(hr)) return hr;
    ComPtr<ID3D11RenderTargetView> target;
    hr = device_->CreateRenderTargetView(back_buffer.Get(), nullptr, &target);
    if (FAILED(hr)) return hr;
    back_buffer_ = back_buffer;
    target_ = target;
    return S_OK;
}

// Matches the swap chain to the current client area; the user may move, resize or maximize the window.
HRESULT Presentation::sync_windowed_buffers() noexcept {
    if (mode_ != DisplayMode::Windowed || !window_ || !swap_chain_ || !device_) return E_UNEXPECTED;
    RECT client = {};
    if (!GetClientRect(window_, &client)) return HRESULT_FROM_WIN32(GetLastError());
    const UINT width = static_cast<UINT>(std::max<LONG>(0, client.right - client.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(0, client.bottom - client.top));
    if (!width || !height || (width == output_width_ && height == output_height_)) return S_OK;
    ComPtr<ID3D11DeviceContext> context;
    device_->GetImmediateContext(&context);
    if (!context) return E_FAIL;
    const UINT previous_width = output_width_;
    const UINT previous_height = output_height_;
    context->OMSetRenderTargets(0, nullptr, nullptr);
    target_.Reset();
    back_buffer_.Reset();
    HRESULT hr = swap_chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_B8G8R8A8_UNORM,
        allow_tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
    if (SUCCEEDED(hr)) hr = create_back_buffer();
    if (FAILED(hr)) {
        target_.Reset();
        back_buffer_.Reset();
        const HRESULT rollback = swap_chain_->ResizeBuffers(0, previous_width, previous_height,
            DXGI_FORMAT_B8G8R8A8_UNORM, allow_tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
        const HRESULT restored = FAILED(rollback) ? rollback : create_back_buffer();
        return FAILED(restored) ? restored : hr;
    }
    output_width_ = width;
    output_height_ = height;
    return S_OK;
}

void Presentation::forget_game_frame() noexcept { game_frame_.Reset(); }

HRESULT Presentation::copy_region(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source, std::size_t index,
    RECT pixels, ID3D11ShaderResourceView*& copy) noexcept {
    if (index >= region_copies_.size() || pixels.left < 0 || pixels.top < 0 || pixels.left >= pixels.right ||
        pixels.top >= pixels.bottom) return E_INVALIDARG;
    ComPtr<ID3D11Resource> resource;
    source->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(resource.As(&texture))) return E_INVALIDARG;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (static_cast<UINT>(pixels.right) > desc.Width || static_cast<UINT>(pixels.bottom) > desc.Height) return E_INVALIDARG;
    auto& region = region_copies_[index];
    const UINT width = static_cast<UINT>(pixels.right - pixels.left);
    const UINT height = static_cast<UINT>(pixels.bottom - pixels.top);
    if (!region.texture || region.width != width || region.height != height) {
        region = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;
        HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &region.texture);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(region.texture.Get(), nullptr, &region.view);
        if (FAILED(hr)) {
            region = {};
            return hr;
        }
        region.width = width;
        region.height = height;
    }
    const D3D11_BOX box{static_cast<UINT>(pixels.left), static_cast<UINT>(pixels.top), 0,
        static_cast<UINT>(pixels.right), static_cast<UINT>(pixels.bottom), 1};
    context->CopySubresourceRegion(region.texture.Get(), 0, 0, 0, 0, texture.Get(), 0, &box);
    copy = region.view.Get();
    return S_OK;
}

namespace {
// Over an enlarged window (dest: its output pixels; source: its game surface pixels), draws the view at native size
// (render = output - offset) where the window's pixel equals the kept background, outside the window's own place.
constexpr char margin_shader[] = R"(
Texture2D<float4> surface : register(t0);
Texture2D<float4> background : register(t1);
cbuffer Margins : register(b0) { int4 dest; int4 source; int4 offset; };
float4 vertex_main(uint id : SV_VertexID) : SV_Position {
    float2 corner = float2((id << 1) & 2, id & 2);
    return float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 pixel_main(float4 position : SV_Position) : SV_Target {
    int2 pixel = int2(position.xy);
    int2 size = source.zw - source.xy;
    int2 texel = clamp(int2((float2(pixel - dest.xy) + 0.5) * float2(size) / float2(dest.zw - dest.xy)), int2(0, 0), size - 1);
    float3 window = surface.Load(int3(source.xy + texel, 0)).rgb;
    float3 kept = background.Load(int3(texel, 0)).rgb;
    if (any(abs(window - kept) > 0.5 / 255.0)) discard;
    int2 view = pixel - offset.xy;
    if (all(view >= source.xy) && all(view < source.zw)) discard;
    return float4(surface.Load(int3(view, 0)).rgb, 1);
}
)";

RECT pixel_rect(const Rect& rect) noexcept {
    return {static_cast<LONG>(rect.left), static_cast<LONG>(rect.top), static_cast<LONG>(rect.right),
        static_cast<LONG>(rect.bottom)};
}
}

ID3D11ShaderResourceView* Presentation::window_background(ID3D11DeviceContext* context, ID3D11Texture2D* surface,
    RECT rect, std::array<bool, max_present_windows>& used) noexcept {
    for (std::size_t index = 0; index < window_backgrounds_.size(); ++index) {
        auto& entry = window_backgrounds_[index];
        if (entry.texture && !used[index] && EqualRect(&entry.rect, &rect)) {
            used[index] = true;
            return entry.view.Get();
        }
    }
    std::size_t index = 0;
    while (index < window_backgrounds_.size() && (used[index] || window_backgrounds_[index].texture)) ++index;
    if (index == window_backgrounds_.size()) return nullptr;
    // A new window: what its rectangle showed in the previous frame, before the window was drawn.
    if (!previous_surface_ || !surface) return nullptr;
    D3D11_TEXTURE2D_DESC desc{}, current{};
    previous_surface_->GetDesc(&desc);
    surface->GetDesc(&current);
    if (desc.Width != current.Width || desc.Height != current.Height || desc.Format != current.Format ||
        rect.left < 0 || rect.top < 0 || rect.right - rect.left < 8 || rect.bottom - rect.top < 8 ||
        static_cast<UINT>(rect.right) > desc.Width || static_cast<UINT>(rect.bottom) > desc.Height) return nullptr;
    auto& entry = window_backgrounds_[index];
    entry = {};
    used[index] = true;
    entry.rect = rect;
    desc.Width = static_cast<UINT>(rect.right - rect.left);
    desc.Height = static_cast<UINT>(rect.bottom - rect.top);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &entry.texture))) {
        entry = {};
        return nullptr;
    }
    // A window that already showed in the previous frame (shown again after it was left out of the window list)
    // has no background to keep: its middle is the same in both frames. It is then enlarged whole, as before.
    D3D11_TEXTURE2D_DESC sample = desc;
    sample.Width = 16;
    sample.Height = 8;
    sample.Usage = D3D11_USAGE_STAGING;
    sample.BindFlags = 0;
    sample.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&sample, nullptr, &staging))) return nullptr;
    const UINT x = static_cast<UINT>(rect.left + (rect.right - rect.left) / 2 - 4);
    const UINT y = static_cast<UINT>(rect.top + (rect.bottom - rect.top) / 2 - 4);
    const D3D11_BOX middle{x, y, 0, x + 8, y + 8, 1};
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, previous_surface_.Get(), 0, &middle);
    context->CopySubresourceRegion(staging.Get(), 0, 8, 0, 0, surface, 0, &middle);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return nullptr;
    bool same = true;
    for (UINT row = 0; row < 8 && same; ++row) {
        const auto* line = static_cast<const std::uint8_t*>(mapped.pData) + row * mapped.RowPitch;
        same = std::memcmp(line, line + 32, 32) == 0;
    }
    context->Unmap(staging.Get(), 0);
    if (same) return nullptr;
    if (FAILED(device_->CreateShaderResourceView(entry.texture.Get(), nullptr, &entry.view))) return nullptr;
    const D3D11_BOX box{static_cast<UINT>(rect.left), static_cast<UINT>(rect.top), 0,
        static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom), 1};
    context->CopySubresourceRegion(entry.texture.Get(), 0, 0, 0, 0, previous_surface_.Get(), 0, &box);
    return entry.view.Get();
}

HRESULT Presentation::draw_window_margins(ID3D11DeviceContext* context, Compositor& compositor,
    ID3D11ShaderResourceView* source, ID3D11ShaderResourceView* background, const PresentRegion& window,
    const PresentRegion& view) noexcept {
    if (!margin_pixel_shader_) {
        ComPtr<ID3DBlob> vertex_code, pixel_code;
        HRESULT hr = D3DCompile(margin_shader, sizeof(margin_shader) - 1, nullptr, nullptr, nullptr, "vertex_main",
            "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vertex_code, nullptr);
        if (SUCCEEDED(hr)) hr = D3DCompile(margin_shader, sizeof(margin_shader) - 1, nullptr, nullptr, nullptr,
            "pixel_main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pixel_code, nullptr);
        if (SUCCEEDED(hr)) hr = device_->CreateVertexShader(vertex_code->GetBufferPointer(),
            vertex_code->GetBufferSize(), nullptr, &margin_vertex_shader_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(pixel_code->GetBufferPointer(),
            pixel_code->GetBufferSize(), nullptr, &margin_pixel_shader_);
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = 48;
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&buffer, nullptr, &margin_constants_);
        if (FAILED(hr)) {
            margin_pixel_shader_.Reset();
            return hr;
        }
    }
    const RECT dest = pixel_rect(window.destination);
    const RECT pixels = pixel_rect(window.source);
    const std::int32_t constants[12] = {dest.left, dest.top, dest.right, dest.bottom,
        pixels.left, pixels.top, pixels.right, pixels.bottom,
        static_cast<std::int32_t>(view.destination.left - view.source.left),
        static_cast<std::int32_t>(view.destination.top - view.source.top), 0, 0};
    context->UpdateSubresource(margin_constants_.Get(), 0, nullptr, constants, 0, 0);
    const D3D11_VIEWPORT viewport{static_cast<float>(dest.left), static_cast<float>(dest.top),
        static_cast<float>(dest.right - dest.left), static_cast<float>(dest.bottom - dest.top), 0, 1};
    ID3D11RenderTargetView* target = target_.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(nullptr);
    context->RSSetViewports(1, &viewport);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(margin_vertex_shader_.Get(), nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(margin_pixel_shader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* views[] = {source, background};
    context->PSSetShaderResources(0, 2, views);
    ID3D11Buffer* buffer = margin_constants_.Get();
    context->PSSetConstantBuffers(0, 1, &buffer);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* empty[] = {nullptr, nullptr};
    context->PSSetShaderResources(0, 2, empty);
    compositor.invalidate_renderer_bindings();
    return S_OK;
}

// Draws a layout with more than one region or a scale other than the output fit. Each region is copied into its own
// output pixels (map_clip), later regions over earlier ones. Enlarged regions are filtered with NIS when the canvas is
// shown at native size; otherwise, and for 1:1 regions, PresentSharp samples the nearest texel.
HRESULT Presentation::draw_layout(ID3D11DeviceContext* context, Compositor& compositor,
    ID3D11ShaderResourceView* source, const PresentLayout& layout, const ScreenTransform& transform,
    PresentView view) noexcept {
    // A menu over a game is shown on the last presented game view, as the game itself leaves it around the menu.
    if (view == PresentView::Menu && game_frame_) {
        D3D11_TEXTURE2D_DESC saved{}, current{};
        game_frame_->GetDesc(&saved);
        back_buffer_->GetDesc(&current);
        if (saved.Width == current.Width && saved.Height == current.Height) context->CopyResource(back_buffer_.Get(), game_frame_.Get());
    }
    const bool native = transform.scale == 1.0 && transform.offset_x == 0.0 && transform.offset_y == 0.0;
    // In a ScaledSidebar layout, region 1 is the view at native size and regions from 3 on are game windows.
    ComPtr<ID3D11Texture2D> surface;
    if (view == PresentView::ScaledSidebar) {
        ComPtr<ID3D11Resource> resource;
        source->GetResource(&resource);
        resource.As(&surface);
    }
    std::array<ID3D11ShaderResourceView*, std::tuple_size_v<decltype(PresentLayout::regions)>> backgrounds{};
    if (view == PresentView::ScaledSidebar && native && surface) {
        std::array<bool, max_present_windows> used{};
        for (std::size_t index = 3; index < layout.count; ++index)
            backgrounds[index] = window_background(context, surface.Get(), pixel_rect(layout.regions[index].source), used);
        // The background of a window that is gone no longer matches: another window opened there later covers a
        // view that has moved on. Menus in between keep the backgrounds.
        for (std::size_t index = 0; index < window_backgrounds_.size(); ++index)
            if (!used[index]) window_backgrounds_[index] = {};
    }
    for (std::size_t index = 0; index < layout.count; ++index) {
        const auto& region = layout.regions[index];
        const RECT canvas_rect{static_cast<LONG>(region.destination.left), static_cast<LONG>(region.destination.top),
            static_cast<LONG>(region.destination.right), static_cast<LONG>(region.destination.bottom)};
        RECT clip{};
        if (!transform.map_clip(canvas_rect, clip)) continue;
        ID3D11ShaderResourceView* region_source = source;
        Rect region_rect = region.source;
        Sampling sampling = Sampling::PresentSharp;
        // An enlarged region is filtered from a copy of its own pixels, so the game surface beside it (moving
        // figures next to a window) does not show along its edges.
        UINT source_width = render_width_, source_height = render_height_;
        RECT source_pixels{static_cast<LONG>(region.source.left), static_cast<LONG>(region.source.top),
            static_cast<LONG>(region.source.right), static_cast<LONG>(region.source.bottom)};
        if (region.scaled()) {
            ID3D11ShaderResourceView* copy = nullptr;
            const HRESULT copied = copy_region(context, source, index, source_pixels, copy);
            if (copied == E_OUTOFMEMORY) return copied;
            if (SUCCEEDED(copied)) {
                region_source = copy;
                source_width = static_cast<UINT>(source_pixels.right - source_pixels.left);
                source_height = static_cast<UINT>(source_pixels.bottom - source_pixels.top);
                source_pixels = {0, 0, static_cast<LONG>(source_width), static_cast<LONG>(source_height)};
                region_rect = {0, 0, static_cast<float>(source_width), static_cast<float>(source_height)};
            }
        }
        if (region.scaled() && native && upscaler_ == Upscaler::Nis) {
            ID3D11ShaderResourceView* empty = nullptr;
            context->PSSetShaderResources(0, 1, &empty);
            ID3D11ShaderResourceView* scaled = nullptr;
            const HRESULT hr = nis_scaler_.upscale_region(context, region_source, source_width, source_height,
                source_pixels, layout.canvas.width, layout.canvas.height, canvas_rect, &scaled);
            if (SUCCEEDED(hr)) {
                region_source = scaled;
                region_rect = region.destination;
                sampling = Sampling::Center;
            } else if (hr != E_INVALIDARG) {
                const HRESULT removed = device_->GetDeviceRemovedReason();
                if (FAILED(removed)) return removed;
                report_nis_fallback("region scaling", hr);
                nis_scaler_.reset();
                upscaler_ = Upscaler::PresentSharp;
            }
        }
        const HRESULT hr = compositor.copy(context, target_.Get(), region_source, output_width_, output_height_,
            region_rect, transform.map(region.destination), clip, sampling);
        if (FAILED(hr)) return hr;
        if (backgrounds[index]) {
            const HRESULT margins = draw_window_margins(context, compositor, source, backgrounds[index], region,
                layout.regions[1]);
            if (FAILED(margins)) {
                const HRESULT removed = device_->GetDeviceRemovedReason();
                if (FAILED(removed)) return removed;
            }
        }
    }
    // The next frame finds the background of a newly shown window here.
    if (view == PresentView::ScaledSidebar && surface) {
        D3D11_TEXTURE2D_DESC desc{}, kept{};
        surface->GetDesc(&desc);
        if (previous_surface_) previous_surface_->GetDesc(&kept);
        if (!previous_surface_ || kept.Width != desc.Width || kept.Height != desc.Height || kept.Format != desc.Format) {
            desc.BindFlags = 0;
            desc.MiscFlags = 0;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.CPUAccessFlags = 0;
            previous_surface_.Reset();
            if (FAILED(device_->CreateTexture2D(&desc, nullptr, &previous_surface_))) previous_surface_.Reset();
        }
        if (previous_surface_) context->CopyResource(previous_surface_.Get(), surface.Get());
    }
    if (view == PresentView::ScaledSidebar) {
        D3D11_TEXTURE2D_DESC desc{};
        back_buffer_->GetDesc(&desc);
        D3D11_TEXTURE2D_DESC saved{};
        if (game_frame_) game_frame_->GetDesc(&saved);
        if (!game_frame_ || saved.Width != desc.Width || saved.Height != desc.Height) {
            desc.BindFlags = 0;
            desc.MiscFlags = 0;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.CPUAccessFlags = 0;
            game_frame_.Reset();
            if (FAILED(device_->CreateTexture2D(&desc, nullptr, &game_frame_))) game_frame_.Reset();
        }
        if (game_frame_) context->CopyResource(game_frame_.Get(), back_buffer_.Get());
    }
    return S_OK;
}

HRESULT Presentation::draw(ID3D11DeviceContext* context, Compositor& compositor, ID3D11ShaderResourceView* source,
    Rect source_rect, Rect render_rect, const PresentFrame& frame) noexcept {
    if (!context || !source || !target_) return E_INVALIDARG;
    ComPtr<ID3D11Device> context_device;
    context->GetDevice(&context_device);
    if (context_device.Get() != device_.Get()) return E_INVALIDARG;
    if (mode_ == DisplayMode::Windowed) {
        if (IsIconic(window_)) return S_FALSE;
        const HRESULT synced = sync_windowed_buffers();
        if (FAILED(synced)) return synced;
    }
    PresentLayout layout;
    if (!PresentLayout::create(frame, {render_width_, render_height_}, ui_scale_, layout)) return E_INVALIDARG;
    ScreenTransform transform;
    if (!ScreenTransform::create(layout.canvas.width, layout.canvas.height, output_width_, output_height_, transform))
        return E_INVALIDARG;
    const float clear[] = {0, 0, 0, 1};
    context->ClearRenderTargetView(target_.Get(), clear);
    if (!layout.identity()) {
        const HRESULT hr = draw_layout(context, compositor, source, layout, transform, frame.view);
        if (FAILED(hr) || !show_fps_) return hr;
        return fps_overlay_.draw(device_.Get(), context, compositor, target_.Get(), output_width_, output_height_);
    }
    Rect destination = transform.map(render_rect);
    ID3D11ShaderResourceView* presentation_source = source;
    Sampling sampling = Sampling::PresentSharp;
    RECT bounds{};
    if (upscaler_ == Upscaler::Nis && transform.scale > 1.0 && transform.scale <= 2.0 &&
        source_rect.left == 0 && source_rect.top == 0 && source_rect.right == render_width_ &&
        source_rect.bottom == render_height_ && render_rect.left == 0 && render_rect.top == 0 &&
        render_rect.right == render_width_ && render_rect.bottom == render_height_ &&
        transform.map_clip({0, 0, static_cast<LONG>(render_width_), static_cast<LONG>(render_height_)}, bounds)) {
        const UINT width = static_cast<UINT>(bounds.right - bounds.left);
        const UINT height = static_cast<UINT>(bounds.bottom - bounds.top);
        if (width >= render_width_ && height >= render_height_ &&
            width <= render_width_ * 2 && height <= render_height_ * 2) {
            ID3D11ShaderResourceView* empty = nullptr;
            context->PSSetShaderResources(0, 1, &empty);
            HRESULT hr = nis_scaler_.upscale(context, source, render_width_, render_height_, width, height,
                &presentation_source);
            if (FAILED(hr)) {
                const HRESULT removed = device_->GetDeviceRemovedReason();
                if (FAILED(removed)) return removed;
                report_nis_fallback("scaling", hr);
                nis_scaler_.reset();
                upscaler_ = Upscaler::PresentSharp;
            } else {
                source_rect = {0, 0, static_cast<float>(width), static_cast<float>(height)};
                destination = {static_cast<float>(bounds.left), static_cast<float>(bounds.top),
                    static_cast<float>(bounds.right), static_cast<float>(bounds.bottom)};
                sampling = Sampling::Center;
            }
        }
    }
    const HRESULT hr = compositor.copy(context, target_.Get(), presentation_source, output_width_, output_height_,
        source_rect, destination, {0, 0, static_cast<LONG>(output_width_), static_cast<LONG>(output_height_)}, sampling);
    if (FAILED(hr) || !show_fps_) return hr;
    return fps_overlay_.draw(device_.Get(), context, compositor, target_.Get(), output_width_, output_height_);
}

HRESULT Presentation::present(const FrameCounters& counters) noexcept {
    if (!swap_chain_) return E_UNEXPECTED;
    const HRESULT hr = swap_chain_->Present(vsync_ ? 1 : 0, !vsync_ && allow_tearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (SUCCEEDED(hr) && show_fps_) fps_overlay_.frame_presented(counters, show_fps_ == 2);
    return hr;
}

}
