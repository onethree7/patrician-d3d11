#include "presentation.hpp"
#include "diagnostics.hpp"
#include "screen_transform.hpp"

#include <algorithm>
#include <commctrl.h>
#include <cstring>
#include "shaders/presentation_shaders.hpp"
#include <cstdio>
#include <dxgi1_5.h>

using Microsoft::WRL::ComPtr;

namespace {

void report_nis_fallback(const char* stage, HRESULT hr) noexcept {
    // DIAG(fallback)
    sgl::log_line("NVIDIA Image Scaling %s failed (0x%08lX); using PresentSharp", stage, static_cast<unsigned long>(hr));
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

    const LONG_PTR borderless_style = (previous_style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE)) | WS_POPUP;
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
        smooth_ships_ = config.smooth_ships;
        set_show_fps(config.show_fps);
        // DIAG(info)
        log_line("display settings: %ux%u %s, ui_scale %u/%u, upscaler %s, vsync %d, max_fps %u, show_fps %u, smooth_ships %d",
            config.size.width, config.size.height, config.mode == DisplayMode::Windowed ? "windowed" : "borderless",
            config.ui_scale, ui_scale_unit, upscaler_ == Upscaler::Nis ? "nis" : "present_sharp",
            config.vsync ? 1 : 0, config.max_fps,
            config.show_fps, config.smooth_ships ? 1 : 0);
    }
    if (FAILED(hr)) {
        error = hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) ?
            std::string("The selected windowed resolution does not fit within the monitor work area; choose a lower resolution or borderless mode.") :
            "Cannot create the D3D11 swap chain for " + std::to_string(config.size.width) + "x" +
            std::to_string(config.size.height) + (config.mode == DisplayMode::Windowed ? " windowed" : " borderless") +
            " (game image " + std::to_string(game.width) + "x" + std::to_string(game.height) + ")";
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

    // Alt+Enter switches the mode once per press (bit 30: key repeat). The game takes its WM_SYSKEYUP for a pressed Enter
    // and opens the chat line; its WM_SYSCHAR would sound the system beep.
    if ((message == WM_SYSKEYDOWN || message == WM_SYSKEYUP || message == WM_SYSCHAR) && wparam == VK_RETURN) {
        if (message == WM_SYSKEYDOWN && !(lparam & (1 << 30))) presentation->toggle_display_mode();
        return 0;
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
    sidebar_backdrop_.Reset();
    margin_vertex_shader_.Reset();
    margin_pixel_shader_.Reset();
    margin_constants_.Reset();
    margin_backdrop_view_.Reset();
    margin_backdrop_.Reset();
    nis_scaler_.reset();
    swap_chain_.Reset();
    if (context) context->Flush();
    device_.Reset();
    render_width_ = render_height_ = output_width_ = output_height_ = 0;
    original_style_ = original_extended_style_ = 0;
    original_window_rect_ = {};
    mode_ = DisplayMode::Borderless;
    window_change_in_progress_ = false;
    max_fps_ = DisplayConfig{}.max_fps;
    vsync_ = DisplayConfig{}.vsync;
    smooth_ships_ = DisplayConfig{}.smooth_ships;
    allow_tearing_ = false;
    upscaler_ = Upscaler::PresentSharp;
    show_fps_ = 0;
    ui_scale_ = ui_scale_unit;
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
    ComPtr<IDXGISwapChain> chain;
    hr = factory->CreateSwapChain(device, &desc, &chain);
    // Some D3D11 translation layers under Wine report tearing support but create no flip-model swap chain; the bitblt
    // model needs neither, and frames then wait for the vertical blank or tear as the layer presents them.
    if (FAILED(hr) && tearing_supported) {
        // DIAG(fallback)
        log_line("flip-model swap chain failed (0x%08lX); presenting with the bitblt model",
            static_cast<unsigned long>(hr));
        tearing_supported = FALSE;
        desc.BufferCount = 1;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        desc.Flags = 0;
        hr = factory->CreateSwapChain(device, &desc, &chain);
    }
    if (FAILED(hr)) { restore_window(window, original_style, original_extended_style, original_window_rect); return hr; }
    // DXGI's own Alt+Enter would put the chain into exclusive fullscreen, where a tearing present is invalid. The
    // association only holds when it is made after the swap chain.
    const HRESULT association = factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    if (FAILED(association)) {
        // DIAG(fallback)
        log_line("disabling DXGI's Alt+Enter failed (0x%08lX)", static_cast<unsigned long>(association));
    }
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

HRESULT Presentation::set_render_size(UINT width, UINT height, unsigned ui_scale) noexcept {
    if (!swap_chain_ || !is_supported_game_size({width, height}, ui_scale)) return E_INVALIDARG;
    if (mode_ == DisplayMode::Windowed) {
        // A user-maximized or minimized window keeps its state; the frame is scaled into it.
        if (!IsIconic(window_) && !IsZoomed(window_)) {
            PresentLayout layout;
            if (!PresentLayout::create({PresentView::ScaledSidebar}, {width, height}, ui_scale, layout))
                return E_INVALIDARG;
            window_change_in_progress_ = true;
            // A window coming from borderless mode has no position to keep.
            const HRESULT placed = place_windowed_window(window_, layout.canvas.width, layout.canvas.height,
                (GetWindowLongPtrW(window_, GWL_STYLE) & WS_THICKFRAME) != 0);
            window_change_in_progress_ = false;
            if (FAILED(placed)) return placed;
        }
        const HRESULT synced = sync_buffers();
        if (FAILED(synced)) return synced;
    }
    render_width_ = width;
    render_height_ = height;
    ui_scale_ = ui_scale;
    return S_OK;
}

void Presentation::toggle_display_mode() noexcept {
    const DisplayMode previous = mode_;
    for (; revealed_cursor_count_; --revealed_cursor_count_) ShowCursor(FALSE);
    HRESULT hr = S_OK;
    if (previous == DisplayMode::Windowed) {
        mode_ = DisplayMode::Borderless;
        window_change_in_progress_ = true;
        hr = size_window_to_monitor(window_, output_rect_);
        window_change_in_progress_ = false;
        // The game captures only once (FUN_004c0d30) and took the refused capture of windowed mode for it.
        if (SUCCEEDED(hr)) SetCapture(window_);
    } else {
        mode_ = DisplayMode::Windowed;
        if (GetCapture() == window_) ReleaseCapture();
        hr = set_render_size(render_width_, render_height_);
    }
    if (SUCCEEDED(hr)) return;
    mode_ = previous;
    // DIAG(fallback)
    log_line("switching between windowed and borderless failed (0x%08lX)", static_cast<unsigned long>(hr));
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

// Matches the swap chain to the current client area; the user may move, resize or maximize the window or switch the mode.
HRESULT Presentation::sync_buffers() noexcept {
    if (!window_ || !swap_chain_ || !device_) return E_UNEXPECTED;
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
RECT pixel_rect(const Rect& rect) noexcept {
    return {static_cast<LONG>(rect.left), static_cast<LONG>(rect.top), static_cast<LONG>(rect.right),
        static_cast<LONG>(rect.bottom)};
}
}

void Presentation::hide_popups_in_sidebar(ID3D11DeviceContext* context, const PresentLayout& layout,
    const RECT& sidebar) noexcept {
    ID3D11Texture2D* const copy = region_copies_[sidebar_present_region].texture.Get();
    D3D11_TEXTURE2D_DESC desc{};
    copy->GetDesc(&desc);
    bool covered = false;
    for (std::size_t index = fixed_present_regions; index < layout.count; ++index) {
        RECT part = pixel_rect(layout.regions[index].source);
        if (!IntersectRect(&part, &part, &sidebar)) continue;
        covered = true;
        if (!sidebar_backdrop_) continue;
        const D3D11_BOX box{static_cast<UINT>(part.left - sidebar.left), static_cast<UINT>(part.top - sidebar.top), 0,
            static_cast<UINT>(part.right - sidebar.left), static_cast<UINT>(part.bottom - sidebar.top), 1};
        context->CopySubresourceRegion(copy, 0, box.left, box.top, 0, sidebar_backdrop_.Get(), 0, &box);
    }
    if (covered) return;
    D3D11_TEXTURE2D_DESC saved{};
    if (sidebar_backdrop_) sidebar_backdrop_->GetDesc(&saved);
    if (!sidebar_backdrop_ || saved.Width != desc.Width || saved.Height != desc.Height) {
        desc.BindFlags = 0;
        sidebar_backdrop_.Reset();
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &sidebar_backdrop_))) return;
    }
    context->CopyResource(sidebar_backdrop_.Get(), copy);
}

HRESULT Presentation::ensure_margin_backdrop() noexcept {
    D3D11_TEXTURE2D_DESC desc{};
    back_buffer_->GetDesc(&desc);
    if (margin_backdrop_) {
        D3D11_TEXTURE2D_DESC current{};
        margin_backdrop_->GetDesc(&current);
        if (current.Width == desc.Width && current.Height == desc.Height && current.Format == desc.Format) return S_OK;
        margin_backdrop_view_.Reset();
        margin_backdrop_.Reset();
    }
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.CPUAccessFlags = 0;
    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &margin_backdrop_);
    if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(margin_backdrop_.Get(), nullptr, &margin_backdrop_view_);
    if (FAILED(hr)) {
        margin_backdrop_view_.Reset();
        margin_backdrop_.Reset();
    }
    return hr;
}

HRESULT Presentation::draw_window_margins(ID3D11DeviceContext* context, Compositor& compositor,
    ID3D11ShaderResourceView* coverage, const RECT& dest, const PresentRegion& window, const PresentRegion& view,
    const ScreenTransform& transform) noexcept {
    if (!margin_pixel_shader_) {
        HRESULT hr = device_->CreateVertexShader(margin_vertex_main, sizeof(margin_vertex_main), nullptr,
            &margin_vertex_shader_);
        if (SUCCEEDED(hr)) hr = device_->CreatePixelShader(margin_pixel_main, sizeof(margin_pixel_main), nullptr,
            &margin_pixel_shader_);
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = 48;
        static_assert(sizeof(std::int32_t) * 8 + sizeof(float) * 4 == 48);
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (SUCCEEDED(hr)) hr = device_->CreateBuffer(&buffer, nullptr, &margin_constants_);
        if (FAILED(hr)) {
            margin_pixel_shader_.Reset();
            return hr;
        }
    }
    if (!margin_backdrop_view_) return E_UNEXPECTED;
    const RECT pixels = pixel_rect(window.source);
    struct {
        std::int32_t dest[4];
        std::int32_t source[4];
        float to_game[4];
    } constants{{dest.left, dest.top, dest.right, dest.bottom}, {pixels.left, pixels.top, pixels.right, pixels.bottom},
        {static_cast<float>(1.0 / transform.scale),
            static_cast<float>(transform.offset_x / transform.scale + view.destination.left - view.source.left),
            static_cast<float>(transform.offset_y / transform.scale + view.destination.top - view.source.top), 0}};
    context->UpdateSubresource(margin_constants_.Get(), 0, nullptr, &constants, 0, 0);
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
    ID3D11ShaderResourceView* views[] = {margin_backdrop_view_.Get(), coverage};
    context->PSSetShaderResources(0, 2, views);
    ID3D11Buffer* buffer = margin_constants_.Get();
    context->PSSetConstantBuffers(0, 1, &buffer);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* empty[] = {nullptr, nullptr};
    context->PSSetShaderResources(0, 2, empty);
    compositor.invalidate_renderer_bindings();
    return S_OK;
}

// Draws every frame. Each region of the layout is copied into its own output pixels (map_clip), later regions over
// earlier ones, and filtered once from the game's pixels to those output pixels. With NIS: NIS where that enlarges it
// by up to 2x; beyond, NIS doubles it and a smooth filter finishes the rest. Otherwise, and for regions shown at their
// own size or smaller, PresentSharp. So the interface and the view go through the same filter whether the canvas is
// shown at native size or enlarged to a larger display.
HRESULT Presentation::draw_layout(ID3D11DeviceContext* context, Compositor& compositor,
    ID3D11ShaderResourceView* source, const PresentLayout& layout, const ScreenTransform& transform,
    PresentView view, const WindowCoverage& coverage) noexcept {
    // A menu over a game is shown on the last presented game view, as the game itself leaves it around the menu.
    if (view == PresentView::Menu && game_frame_) {
        D3D11_TEXTURE2D_DESC saved{}, current{};
        game_frame_->GetDesc(&saved);
        back_buffer_->GetDesc(&current);
        if (saved.Width == current.Width && saved.Height == current.Height) context->CopyResource(back_buffer_.Get(), game_frame_.Get());
    }
    // In a ScaledSidebar layout, region 1 is the view at native size and regions from 3 on are game windows; those whose
    // draws all went to the coverage texture show the view where they cover nothing.
    std::array<bool, std::tuple_size_v<decltype(PresentLayout::regions)>> covered{};
    if (view == PresentView::ScaledSidebar && coverage.view && SUCCEEDED(ensure_margin_backdrop())) {
        for (std::size_t index = fixed_present_regions; index < layout.count; ++index) {
            const RECT rect = pixel_rect(layout.regions[index].source);
            for (std::size_t window = 0; window < coverage.count && !covered[index]; ++window)
                covered[index] = EqualRect(&rect, &coverage.windows[window]) != FALSE;
        }
    }
    UINT texture_width = render_width_, texture_height = render_height_;
    {
        ComPtr<ID3D11Resource> resource;
        source->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (resource && SUCCEEDED(resource.As(&texture))) {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            texture_width = desc.Width;
            texture_height = desc.Height;
        }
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
        // An enlarged part of the surface is filtered from a copy of its own pixels, so the game surface beside it
        // (moving figures next to a window) does not show along its edges.
        UINT source_width = texture_width, source_height = texture_height;
        RECT source_pixels{static_cast<LONG>(region.source.left), static_cast<LONG>(region.source.top),
            static_cast<LONG>(region.source.right), static_cast<LONG>(region.source.bottom)};
        Rect output_rect = transform.map(region.destination);
        // The margins show the view and the bars as drawn before any window, not windows listed below this one.
        if (index == fixed_present_regions && std::any_of(covered.begin(), covered.end(), [](bool value) { return value; }))
            context->CopyResource(margin_backdrop_.Get(), back_buffer_.Get());
        const bool enlarged = clip.right - clip.left != source_pixels.right - source_pixels.left ||
            clip.bottom - clip.top != source_pixels.bottom - source_pixels.top;
        const bool whole_surface = source_pixels.left == 0 && source_pixels.top == 0 &&
            static_cast<UINT>(source_pixels.right) == texture_width &&
            static_cast<UINT>(source_pixels.bottom) == texture_height;
        if (enlarged && !whole_surface) {
            ID3D11ShaderResourceView* copy = nullptr;
            const HRESULT copied = copy_region(context, source, index, source_pixels, copy);
            if (copied == E_OUTOFMEMORY) return copied;
            if (SUCCEEDED(copied)) {
                if (view == PresentView::ScaledSidebar && index == sidebar_present_region)
                    hide_popups_in_sidebar(context, layout, source_pixels);
                region_source = copy;
                source_width = static_cast<UINT>(source_pixels.right - source_pixels.left);
                source_height = static_cast<UINT>(source_pixels.bottom - source_pixels.top);
                source_pixels = {0, 0, static_cast<LONG>(source_width), static_cast<LONG>(source_height)};
                region_rect = {0, 0, static_cast<float>(source_width), static_cast<float>(source_height)};
            }
        }
        if (enlarged && upscaler_ == Upscaler::Nis) {
            ID3D11ShaderResourceView* empty = nullptr;
            context->PSSetShaderResources(0, 1, &empty);
            ID3D11ShaderResourceView* scaled = nullptr;
            const LONG region_width = source_pixels.right - source_pixels.left;
            const LONG region_height = source_pixels.bottom - source_pixels.top;
            // Beyond NIS's 2x (the interface of a ui scale on a larger display, such as 1.75x at 1920x1080 shown
            // at 2560x1440), NIS doubles the region and a smooth filter finishes the remaining step.
            const bool beyond_nis = clip.right - clip.left > 2 * region_width || clip.bottom - clip.top > 2 * region_height;
            const HRESULT hr = beyond_nis ?
                nis_scaler_.upscale_region_double(context, region_source, source_width, source_height, source_pixels,
                    &scaled) :
                nis_scaler_.upscale_region(context, region_source, source_width, source_height,
                    source_pixels, output_width_, output_height_, clip, &scaled);
            if (SUCCEEDED(hr) && beyond_nis) {
                region_source = scaled;
                region_rect = {0, 0, static_cast<float>(2 * region_width), static_cast<float>(2 * region_height)};
                sampling = Sampling::Smooth;
            } else if (SUCCEEDED(hr)) {
                region_source = scaled;
                output_rect = {static_cast<float>(clip.left), static_cast<float>(clip.top),
                    static_cast<float>(clip.right), static_cast<float>(clip.bottom)};
                region_rect = output_rect;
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
            region_rect, output_rect, clip, sampling);
        if (FAILED(hr)) return hr;
        if (covered[index]) {
            const HRESULT margins = draw_window_margins(context, compositor, coverage.view, clip, region,
                layout.regions[view_present_region], transform);
            if (FAILED(margins)) {
                const HRESULT removed = device_->GetDeviceRemovedReason();
                if (FAILED(removed)) return removed;
            }
        }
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
    Rect source_rect, Rect render_rect, const PresentFrame& frame, const WindowCoverage& coverage) noexcept {
    if (!context || !source || !target_) return E_INVALIDARG;
    ComPtr<ID3D11Device> context_device;
    context->GetDevice(&context_device);
    if (context_device.Get() != device_.Get()) return E_INVALIDARG;
    if (mode_ == DisplayMode::Windowed && IsIconic(window_)) return S_FALSE;
    const HRESULT synced = sync_buffers();
    if (FAILED(synced)) return synced;
    PresentLayout layout;
    if (!PresentLayout::create(frame, {render_width_, render_height_}, ui_scale_, layout)) return E_INVALIDARG;
    ScreenTransform transform;
    if (!ScreenTransform::create(layout.canvas.width, layout.canvas.height, output_width_, output_height_, transform))
        return E_INVALIDARG;
    const float clear[] = {0, 0, 0, 1};
    context->ClearRenderTargetView(target_.Get(), clear);
    // A frame without a ui scale is one region, the requested part of the source on the canvas; it has none of the
    // ScaledSidebar or Menu treatment.
    const bool identity = layout.identity();
    if (identity) layout.regions[0] = {source_rect, render_rect};
    const HRESULT hr = draw_layout(context, compositor, source, layout, transform,
        identity ? PresentView::Uniform : frame.view, coverage);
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
