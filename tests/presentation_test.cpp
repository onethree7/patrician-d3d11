#include "presentation.hpp"
#include "screen_transform.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <commctrl.h>

using Microsoft::WRL::ComPtr;

namespace {

struct WorkArea {
    RECT rect;
    LONG width;
    LONG height;
};

bool work_area(HWND window, WorkArea& area) {
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    const HMONITOR handle = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (!handle || !GetMonitorInfoW(handle, &info)) return false;
    area = {info.rcWork, info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top};
    return true;
}

SIZE frame_size(HWND window) {
    RECT frame{0, 0, 0, 0};
    if (!AdjustWindowRectEx(&frame, static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)), GetMenu(window) != nullptr,
        static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)))) return {0, 0};
    return {frame.right - frame.left, frame.bottom - frame.top};
}

SIZE expected_windowed_client(HWND window, UINT width, UINT height) {
    WorkArea area = {};
    const SIZE frame = frame_size(window);
    if (!work_area(window, area) || !frame.cx || !frame.cy) return {0, 0};
    return sgl::fit_windowed_client(width, height, area.width - frame.cx, area.height - frame.cy);
}

bool client_is(HWND window, SIZE size) {
    RECT client = {};
    return GetClientRect(window, &client) && client.right - client.left == size.cx &&
        client.bottom - client.top == size.cy;
}

bool output_is(const sgl::Presentation& presentation, SIZE size) {
    D3D11_TEXTURE2D_DESC actual = {};
    presentation.back_buffer()->GetDesc(&actual);
    const auto output = presentation.output_size();
    return output.width == static_cast<UINT>(size.cx) && output.height == static_cast<UINT>(size.cy) &&
        actual.Width == output.width && actual.Height == output.height;
}

std::uint32_t read_pixel(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture, UINT x, UINT y) {
    D3D11_TEXTURE2D_DESC desc = {};
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return 0;
    context->CopyResource(staging.Get(), texture);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return 0;
    std::uint32_t value = 0;
    std::memcpy(&value, static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch + x * 4, sizeof(value));
    context->Unmap(staging.Get(), 0);
    return value;
}

// The original executable strips the frame and requests a topmost fullscreen placement on every mode change.
bool simulate_game_style_reset(HWND window) {
    constexpr LONG_PTR game_style = WS_VISIBLE | WS_CLIPSIBLINGS | WS_SYSMENU | WS_MINIMIZEBOX;
    SetLastError(ERROR_SUCCESS);
    const LONG_PTR previous = SetWindowLongPtrW(window, GWL_STYLE, game_style);
    if (!previous && GetLastError() != ERROR_SUCCESS) return false;
    return SetWindowPos(window, HWND_TOPMOST, 0, 0, 640, 480,
        SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED) != FALSE;
}

bool has_windowed_frame(HWND window) {
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    const LONG_PTR extended_style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    return (style & WS_CAPTION) == WS_CAPTION && (style & WS_THICKFRAME) && (style & WS_MAXIMIZEBOX) &&
        !(style & WS_POPUP) && !(extended_style & WS_EX_TOPMOST);
}
}

int main() {
    HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 8, 8,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 1;
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return 13;
    const LONG monitor_width = monitor.rcMonitor.right - monitor.rcMonitor.left;
    const LONG monitor_height = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
    {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
            D3D11_SDK_VERSION, &device, nullptr, &context))) return 2;
        sgl::Presentation presentation;
        if (presentation.present() != E_UNEXPECTED || presentation.initialize(device.Get(), window, 0, 8) != E_INVALIDARG ||
            FAILED(presentation.initialize(device.Get(), window, 8, 8))) return 3;
        RECT client = {};
        if (!GetClientRect(window, &client) || client.right - client.left != monitor_width ||
            client.bottom - client.top != monitor_height || !(GetWindowLongPtrW(window, GWL_STYLE) & WS_POPUP)) return 14;
        const auto render_size = presentation.render_size();
        const auto output_size = presentation.output_size();
        if (render_size.width != 8 || render_size.height != 8 ||
            output_size.width != static_cast<UINT>(monitor_width) ||
            output_size.height != static_cast<UINT>(monitor_height)) return 15;
        D3D11_TEXTURE2D_DESC back_buffer_desc = {};
        presentation.back_buffer()->GetDesc(&back_buffer_desc);
        if (back_buffer_desc.Width != static_cast<UINT>(monitor_width) ||
            back_buffer_desc.Height != static_cast<UINT>(monitor_height)) return 16;
        for (const auto& requested : std::array<std::array<int, 2>, 2>{{{1280, 1024}, {800, 600}}}) {
            if (!SetWindowPos(window, nullptr, 0, 0, requested[0], requested[1],
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW)) return 17;
            RECT guarded_client = {};
            RECT guarded_window = {};
            if (!GetClientRect(window, &guarded_client) || !GetWindowRect(window, &guarded_window) ||
                guarded_client.right - guarded_client.left != monitor_width ||
                guarded_client.bottom - guarded_client.top != monitor_height ||
                guarded_window.left != monitor.rcMonitor.left || guarded_window.top != monitor.rcMonitor.top ||
                guarded_window.right != monitor.rcMonitor.right || guarded_window.bottom != monitor.rcMonitor.bottom) return 18;
        }
        sgl::Compositor compositor;
        if (FAILED(compositor.initialize(device.Get()))) return 4;
        const std::array<std::uint32_t, 4> pixels = {0xff112233, 0xff445566, 0xff778899, 0xffaabbcc};
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = desc.Height = 2;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data = {pixels.data(), 8, 0};
        ComPtr<ID3D11Texture2D> source_texture;
        ComPtr<ID3D11ShaderResourceView> source;
        if (FAILED(device->CreateTexture2D(&desc, &data, &source_texture)) ||
            FAILED(device->CreateShaderResourceView(source_texture.Get(), nullptr, &source))) return 5;
        if (FAILED(presentation.draw(context.Get(), compositor, source.Get(), {0, 0, 2, 2}, {0, 0, 8, 8}))) return 6;
        presentation.back_buffer()->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return 7;
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->CopyResource(staging.Get(), presentation.back_buffer());
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return 8;
        const auto sample = [&](UINT x, UINT y) {
            const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch;
            std::uint32_t value = 0;
            std::memcpy(&value, row + x * 4, sizeof(value));
            return value;
        };
        sgl::ScreenTransform transform;
        if (!sgl::ScreenTransform::create(8, 8, static_cast<unsigned>(monitor_width),
            static_cast<unsigned>(monitor_height), transform)) return 20;
        const UINT left = static_cast<UINT>(transform.offset_x + transform.scale * 2.0);
        const UINT right = static_cast<UINT>(transform.offset_x + transform.scale * 6.0);
        const UINT top = static_cast<UINT>(transform.offset_y + transform.scale * 2.0);
        const UINT bottom = static_cast<UINT>(transform.offset_y + transform.scale * 6.0);
        const bool matches = sample(left, top) == pixels[0] && sample(right, top) == pixels[1] &&
            sample(left, bottom) == pixels[2] && sample(right, bottom) == pixels[3] &&
            (transform.offset_x == 0.0 || sample(0, static_cast<UINT>(monitor_height / 2)) == 0xff000000) &&
            (transform.offset_y == 0.0 || sample(static_cast<UINT>(monitor_width / 2), 0) == 0xff000000);
        context->Unmap(staging.Get(), 0);
        if (!matches) return 9;
        for (std::uint32_t frame = 0; frame < 3; ++frame) {
            if (FAILED(presentation.present())) return 10;
            const std::uint32_t color = 0xff102030u + frame * 0x000b0907u;
            const std::array<std::uint32_t, 4> next_pixels = {color, color, color, color};
            context->UpdateSubresource(source_texture.Get(), 0, nullptr, next_pixels.data(), 8, 0);
            if (FAILED(presentation.draw(context.Get(), compositor, source.Get(), {0, 0, 2, 2}, {0, 0, 8, 8})))
                return 37;
            if (read_pixel(device.Get(), context.Get(), presentation.back_buffer(),
                static_cast<UINT>(monitor_width / 2), static_cast<UINT>(monitor_height / 2)) != color)
                return 38;
        }
        context->UpdateSubresource(source_texture.Get(), 0, nullptr, pixels.data(), 8, 0);
        presentation.close();
        RECT released_client = {};
        if (!SetWindowPos(window, nullptr, 0, 0, 800, 600, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW) ||
            !GetClientRect(window, &released_client) || released_client.right - released_client.left != 800 ||
            released_client.bottom - released_client.top != 600) return 19;
        for (const auto& size : std::array<std::array<UINT, 2>, 4>{{
            {1280, 1024}, {1600, 900}, {1920, 1080}, {2560, 1440}}}) {
            sgl::Presentation configured;
            if (FAILED(configured.initialize(device.Get(), window, size[0], size[1]))) return 11;
            const auto selected = configured.render_size();
            const auto output = configured.output_size();
            D3D11_TEXTURE2D_DESC actual = {};
            configured.back_buffer()->GetDesc(&actual);
            if (selected.width != size[0] || selected.height != size[1] ||
                output.width != static_cast<UINT>(monitor_width) || output.height != static_cast<UINT>(monitor_height) ||
                actual.Width != output.width || actual.Height != output.height) return 12;
        }
        // A ui scale chosen in the game's options changes the game size and the scale together; a size of another
        // scale is refused and changes neither.
        {
            sgl::Presentation scaled;
            if (FAILED(scaled.initialize(device.Get(), window, 2560, 1440))) return 51;
            if (scaled.set_render_size(2276, 1398) != E_INVALIDARG || scaled.ui_scale() != sgl::ui_scale_unit ||
                scaled.set_render_size(2276, 1398, 8) != S_OK || scaled.ui_scale() != 8 ||
                scaled.render_size().width != 2276 || scaled.render_size().height != 1398 ||
                scaled.set_render_size(2560, 1440, 8) != E_INVALIDARG || scaled.ui_scale() != 8 ||
                scaled.render_size().width != 2276 ||
                scaled.set_render_size(2560, 1440, sgl::ui_scale_unit) != S_OK ||
                scaled.ui_scale() != sgl::ui_scale_unit) return 52;
        }
        // Check the configured scaler through the complete presentation path on a 1440p display.
        if (monitor_width == 2560 && monitor_height == 1440) {
            wchar_t directory[MAX_PATH] = {}, filename[MAX_PATH] = {};
            if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"p3d", 0, filename)) return 39;
            const std::filesystem::path config_path(filename);
            struct RemoveFile {
                std::filesystem::path path;
                ~RemoveFile() { std::error_code error; std::filesystem::remove(path, error); }
            } remove_file{config_path};
            {
                std::ofstream config_file(config_path, std::ios::binary | std::ios::trunc);
                config_file << "[display]\nwidth=1920\nheight=1080\nupscaler=nis\n";
                if (!config_file) return 39;
            }
            std::vector<std::uint32_t> pattern(1920 * 1080);
            for (UINT y = 0; y < 1080; ++y) {
                for (UINT x = 0; x < 1920; ++x) {
                    pattern[static_cast<std::size_t>(y) * 1920 + x] =
                        ((x / 3 + y / 5) % 2) ? 0xffe0b040u : 0xff203060u;
                }
            }
            D3D11_TEXTURE2D_DESC pattern_desc = {};
            pattern_desc.Width = 1920;
            pattern_desc.Height = 1080;
            pattern_desc.MipLevels = pattern_desc.ArraySize = 1;
            pattern_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            pattern_desc.SampleDesc.Count = 1;
            pattern_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA pattern_data{pattern.data(), 1920 * 4, 0};
            ComPtr<ID3D11Texture2D> pattern_texture;
            ComPtr<ID3D11ShaderResourceView> pattern_view;
            if (FAILED(device->CreateTexture2D(&pattern_desc, &pattern_data, &pattern_texture)) ||
                FAILED(device->CreateShaderResourceView(pattern_texture.Get(), nullptr, &pattern_view))) return 40;
            const sgl::Rect whole{0, 0, 1920, 1080};
            sgl::Presentation sharp;
            if (FAILED(sharp.initialize(device.Get(), window, 1920, 1080)) ||
                FAILED(sharp.draw(context.Get(), compositor, pattern_view.Get(), whole, whole))) return 41;
            const auto baseline = read_pixel(device.Get(), context.Get(), sharp.back_buffer(), 1001, 1001);
            sharp.close();
            sgl::Presentation nis;
            std::string config_error;
            const HRESULT configured = nis.initialize_configured(device.Get(), window, config_path, config_error);
            if (FAILED(configured) || FAILED(nis.draw(context.Get(), compositor, pattern_view.Get(), whole, whole))) return 42;
            const auto filtered = read_pixel(device.Get(), context.Get(), nis.back_buffer(), 1001, 1001);
            if (filtered == baseline || filtered == 0 || baseline == 0) return 43;
            if (FAILED(nis.present()) || FAILED(nis.draw(context.Get(), compositor, pattern_view.Get(), whole, whole)) ||
                read_pixel(device.Get(), context.Get(), nis.back_buffer(), 1001, 1001) != filtered) return 44;
            nis.close();
            {
                std::ofstream config_file(config_path, std::ios::binary | std::ios::trunc);
                config_file << "[display]\nwidth=1920\nheight=1080\nupscaler=nis\nnis_sharpness=100\n";
                if (!config_file) return 45;
            }
            if (FAILED(nis.initialize_configured(device.Get(), window, config_path, config_error)) ||
                FAILED(nis.draw(context.Get(), compositor, pattern_view.Get(), whole, whole))) return 46;
            if (read_pixel(device.Get(), context.Get(), nis.back_buffer(), 1001, 1001) == filtered) return 47;
            nis.close();
        }
        // Alt+Enter switches between the modes and back, and must not reach DXGI's own fullscreen switch: a tearing
        // present is invalid in exclusive fullscreen.
        for (const char* mode : {"windowed", "borderless"}) {
            wchar_t directory[MAX_PATH] = {}, filename[MAX_PATH] = {};
            if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"p3d", 0, filename)) return 53;
            const std::filesystem::path config_path(filename);
            std::ofstream(config_path, std::ios::binary | std::ios::trunc)
                << "[display]\nwidth=1280\nheight=1024\nmode=" << mode << "\nvsync=0\n";
            sgl::Presentation configured;
            std::string config_error;
            const HRESULT initialized = configured.initialize_configured(device.Get(), window, config_path, config_error);
            std::error_code remove_error;
            std::filesystem::remove(config_path, remove_error);
            if (FAILED(initialized)) return 54;
            ShowWindow(window, SW_SHOW);
            SetForegroundWindow(window);
            const auto draw_and_present = [&] {
                const HRESULT drawn = configured.draw(context.Get(), compositor, source.Get(), {0, 0, 2, 2},
                    {0, 0, 1280, 1024});
                return FAILED(drawn) ? drawn : configured.present();
            };
            const auto pump = [] {
                MSG message = {};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            };
            pump();
            if (FAILED(draw_and_present())) return 55;
            RECT before = {}, after = {};
            if (!GetWindowRect(window, &before)) return 56;
            constexpr LPARAM alt_held = 1 | (0x1c << 16) | (1 << 29);
            for (int press = 0; press < 2; ++press) {
                const bool to_windowed = configured.display_mode() == sgl::DisplayMode::Borderless;
                // The second message is a key repeat and switches nothing.
                if (!PostMessageW(window, WM_SYSKEYDOWN, VK_RETURN, alt_held) ||
                    !PostMessageW(window, WM_SYSKEYDOWN, VK_RETURN, alt_held | (1 << 30))) return 57;
                for (int frame = 0; frame < 10; ++frame) {
                    pump();
                    const HRESULT presented = draw_and_present();
                    if (FAILED(presented)) {
                        std::fprintf(stderr, "Present after Alt+Enter (%s, press %d): 0x%08lX\n", mode, press + 1,
                            static_cast<unsigned long>(presented));
                        // DXGI raises an exception when a swap chain is released in exclusive fullscreen.
                        std::_Exit(58);
                    }
                    Sleep(20);
                }
                const SIZE expected = to_windowed ? expected_windowed_client(window, 1280, 1024) :
                    SIZE{monitor_width, monitor_height};
                if ((configured.display_mode() == sgl::DisplayMode::Windowed) != to_windowed ||
                    has_windowed_frame(window) != to_windowed || !client_is(window, expected) ||
                    (GetCapture() == window) == to_windowed ||
                    !output_is(configured, expected) || configured.render_size().width != 1280) {
                    std::fprintf(stderr, "Alt+Enter did not switch the mode (%s, press %d)\n", mode, press + 1);
                    std::_Exit(59);
                }
            }
            if (!GetWindowRect(window, &after) || !EqualRect(&before, &after)) return 60;
            configured.close();
            ShowWindow(window, SW_HIDE);
        }
        constexpr std::array<std::array<UINT, 2>, 4> resolutions = {{
            {1280, 1024}, {1600, 900}, {1920, 1080}, {2560, 1440}
        }};
        const LONG_PTR borderless_style = GetWindowLongPtrW(window, GWL_STYLE);
        const SIZE fitted = sgl::fit_windowed_client(2560, 1440, 2554, 1361);
        const SIZE unscaled = sgl::fit_windowed_client(1920, 1080, 2554, 1361);
        const SIZE none = sgl::fit_windowed_client(1920, 1080, 0, 1361);
        if (fitted.cx != 2419 || fitted.cy != 1361 || unscaled.cx != 1920 || unscaled.cy != 1080 || none.cx || none.cy)
            return 21;
        for (std::size_t i = 0; i < resolutions.size(); ++i) {
            const auto& size = resolutions[i];
            sgl::Presentation configured;
            if (FAILED(configured.initialize(device.Get(), window, size[0], size[1], sgl::DisplayMode::Windowed)) ||
                configured.display_mode() != sgl::DisplayMode::Windowed) return 22;
            const SIZE expected = expected_windowed_client(window, size[0], size[1]);
            if (!expected.cx || !client_is(window, expected) || !output_is(configured, expected) ||
                !has_windowed_frame(window)) return 23;

            if (!simulate_game_style_reset(window) || !has_windowed_frame(window)) {
                std::fprintf(stderr, "After game style reset: style %08llx, extended style %08llx\n",
                    static_cast<unsigned long long>(GetWindowLongPtrW(window, GWL_STYLE)),
                    static_cast<unsigned long long>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
                return 32;
            }
            if (configured.set_render_size(800, 600) != E_INVALIDARG) return 24;

            RECT before = {};
            if (!GetWindowRect(window, &before)) return 33;
            const auto& next = resolutions[(i + 1) % resolutions.size()];
            if (configured.set_render_size(next[0], next[1]) != S_OK) return 26;
            const SIZE next_expected = expected_windowed_client(window, next[0], next[1]);
            if (!next_expected.cx || !client_is(window, next_expected) || !output_is(configured, next_expected) ||
                configured.render_size().width != next[0] || configured.render_size().height != next[1] ||
                !has_windowed_frame(window)) return 27;
            RECT after = {};
            WorkArea area = {};
            if (!GetWindowRect(window, &after) || !work_area(window, area)) return 29;
            if (after.left != std::clamp(before.left, area.rect.left, area.rect.right - (after.right - after.left)) ||
                after.top != std::clamp(before.top, area.rect.top, area.rect.bottom - (after.bottom - after.top)))
                return 25;

            // A user resize is followed by the next draw; the render size stays unchanged.
            const SIZE frame = frame_size(window);
            const SIZE resized{400, 300};
            if (!SetWindowPos(window, nullptr, 0, 0, resized.cx + frame.cx, resized.cy + frame.cy,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) || !client_is(window, resized)) return 30;
            if (FAILED(configured.draw(context.Get(), compositor, source.Get(), {0, 0, 2, 2},
                {0, 0, static_cast<float>(next[0]), static_cast<float>(next[1])})) ||
                !output_is(configured, resized) || configured.render_size().width != next[0]) return 31;
            if (i == 0) {
                // The frame statistics overlay is drawn over the presented frame and updates from presents.
                configured.set_show_fps(2);
                if (FAILED(configured.draw(context.Get(), compositor, source.Get(), {0, 0, 2, 2},
                    {0, 0, static_cast<float>(next[0]), static_cast<float>(next[1])})) ||
                    read_pixel(device.Get(), context.Get(), configured.back_buffer(), 10, 10) !=
                    sgl::FpsOverlay::background) return 34;
                for (int presented = 0; presented < 4; ++presented) {
                    if (FAILED(configured.present())) return 35;
                    Sleep(200);
                }
                if (configured.fps_overlay().text().find(" fps ") == std::string::npos ||
                    configured.fps_overlay().text().front() == '-') return 36;
                if (configured.fps_overlay().text().find(" ms ") == std::string::npos) return 48;
                configured.set_show_fps(1);
                for (int presented = 0; presented < 4; ++presented) {
                    if (FAILED(configured.present())) return 49;
                    Sleep(200);
                }
                const auto& fps_text = configured.fps_overlay().text();
                if (fps_text.find(" fps") == std::string::npos || fps_text.find(" ms") != std::string::npos) return 50;
            }

            configured.close();
            if (GetWindowLongPtrW(window, GWL_STYLE) != borderless_style) return 28;
        }
    }
    DestroyWindow(window);
    return 0;
}
