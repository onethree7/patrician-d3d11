#include "mouse_input_transform.hpp"

#include "screen_transform.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace {
HHOOK mouse_message_hook = nullptr;
HWND mouse_window = nullptr;
std::atomic<unsigned> logical_width{0};
std::atomic<unsigned> logical_height{0};
std::atomic<unsigned> render_width{0};
std::atomic<unsigned> render_height{0};
// The game thread sets the layout at every present; the message hook reads it.
std::mutex layout_mutex;
sgl::PresentFrame present_frame;
unsigned present_ui_scale = sgl::ui_scale_unit;

// Game (logical) coordinates reach the client in three steps: the logical screen is fitted into the render surface,
// the render surface is arranged on the presented canvas (PresentLayout), and the canvas is fitted into the client,
// which the presentation back buffer always matches.
struct CoordinateChain {
    sgl::ScreenTransform logical_to_render;
    sgl::PresentLayout layout;
    sgl::ScreenTransform canvas_to_client;
};

bool make_chain(unsigned client_width, unsigned client_height, CoordinateChain& chain) noexcept {
    const unsigned render_w = render_width.load(std::memory_order_relaxed);
    const unsigned render_h = render_height.load(std::memory_order_relaxed);
    return sgl::ScreenTransform::create(logical_width.load(std::memory_order_relaxed),
            logical_height.load(std::memory_order_relaxed), render_w, render_h, chain.logical_to_render) &&
        [&] {
            std::lock_guard<std::mutex> lock(layout_mutex);
            return sgl::PresentLayout::create(present_frame, {render_w, render_h}, present_ui_scale, chain.layout);
        }() &&
        sgl::ScreenTransform::create(chain.layout.canvas.width, chain.layout.canvas.height, client_width,
            client_height, chain.canvas_to_client);
}

// Client pixel to game coordinates, clamped to the logical screen; reports whether the point is drawable.
bool client_to_game(const CoordinateChain& chain, float client_x, float client_y, unsigned client_width,
    unsigned client_height, float& game_x, float& game_y) noexcept {
    float canvas_x = 0.0f, canvas_y = 0.0f, render_x = 0.0f, render_y = 0.0f;
    bool inside = chain.canvas_to_client.inverse_client_point(client_x, client_y, client_width, client_height,
        canvas_x, canvas_y);
    inside = chain.layout.to_render(canvas_x, canvas_y, render_x, render_y) && inside;
    const auto& transform = chain.logical_to_render;
    const double x = (render_x - transform.offset_x) / transform.scale;
    const double y = (render_y - transform.offset_y) / transform.scale;
    inside = inside && x >= 0.0 && y >= 0.0 && x < transform.logical_width && y < transform.logical_height;
    game_x = static_cast<float>(std::clamp(x, 0.0, static_cast<double>(transform.logical_width)));
    game_y = static_cast<float>(std::clamp(y, 0.0, static_cast<double>(transform.logical_height)));
    if (game_x >= transform.logical_width) game_x = std::nextafter(static_cast<float>(transform.logical_width), 0.0f);
    if (game_y >= transform.logical_height) game_y = std::nextafter(static_cast<float>(transform.logical_height), 0.0f);
    return inside;
}

bool has_client_coordinates(UINT message) noexcept {
    switch (message) {
    case WM_MOUSEMOVE:
    case WM_MOUSEHOVER:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
        return true;
    default:
        return false;
    }
}

bool is_mouse_button_down(UINT message) noexcept {
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK:
        return true;
    default:
        return false;
    }
}

bool map_mouse_message(MSG& message) noexcept {
    RECT client{};
    if (!GetClientRect(message.hwnd, &client)) return false;
    const LONG width = client.right - client.left;
    const LONG height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return false;

    CoordinateChain chain;
    if (!make_chain(static_cast<unsigned>(width), static_cast<unsigned>(height), chain)) return false;

    const float client_x = static_cast<short>(LOWORD(message.lParam));
    const float client_y = static_cast<short>(HIWORD(message.lParam));
    float game_x = 0.0f;
    float game_y = 0.0f;
    const bool inside_viewport = client_to_game(chain, client_x, client_y,
        static_cast<unsigned>(width), static_cast<unsigned>(height), game_x, game_y);
    if (!inside_viewport && is_mouse_button_down(message.message)) {
        message.message = WM_NULL;
        message.wParam = 0;
        message.lParam = 0;
        return true;
    }

    message.lParam = MAKELPARAM(static_cast<WORD>(static_cast<LONG>(game_x)),
        static_cast<WORD>(static_cast<LONG>(game_y)));
    return true;
}

bool same_frame(const sgl::PresentFrame& a, const sgl::PresentFrame& b) noexcept {
    if (a.view != b.view || a.logical.width != b.logical.width || a.logical.height != b.logical.height ||
        a.window_count != b.window_count) return false;
    for (std::size_t i = 0; i < a.window_count; ++i)
        if (!EqualRect(&a.windows[i], &b.windows[i])) return false;
    return true;
}

// The game keeps the position of the last mouse message. When the layout moves what lies under a resting cursor
// (an enlarged window opens or closes under it), that position now names another place on screen, and the cursor,
// drawn at it, jumps. Sending the resting position again lets the hook map it through the new layout.
void repeat_mouse_position() noexcept {
    POINT point{};
    RECT client{};
    if (!mouse_window || !GetCursorPos(&point) || WindowFromPoint(point) != mouse_window ||
        !ScreenToClient(mouse_window, &point) || !GetClientRect(mouse_window, &client) ||
        !PtInRect(&client, point)) return;
    WPARAM keys = 0;
    if (GetKeyState(VK_LBUTTON) < 0) keys |= MK_LBUTTON;
    if (GetKeyState(VK_RBUTTON) < 0) keys |= MK_RBUTTON;
    if (GetKeyState(VK_MBUTTON) < 0) keys |= MK_MBUTTON;
    if (GetKeyState(VK_SHIFT) < 0) keys |= MK_SHIFT;
    if (GetKeyState(VK_CONTROL) < 0) keys |= MK_CONTROL;
    PostMessageW(mouse_window, WM_MOUSEMOVE, keys, MAKELPARAM(point.x, point.y));
}

LRESULT CALLBACK mouse_message_proc(int code, WPARAM remove_mode, LPARAM data) {
    if (code == HC_ACTION && remove_mode == PM_REMOVE && data) {
        auto* message = reinterpret_cast<MSG*>(data);
        if (message->hwnd == mouse_window && has_client_coordinates(message->message))
            map_mouse_message(*message);
    }
    return CallNextHookEx(mouse_message_hook, code, remove_mode, data);
}
}

namespace sgl {

bool install_mouse_input_transform(HWND window, unsigned game_render_width, unsigned game_render_height,
    unsigned game_width, unsigned game_height) noexcept {
    if (!window || !IsWindow(window) || !game_render_width ||
        !game_render_height || !game_width || !game_height) return false;
    if (mouse_message_hook) return mouse_window == window;

    DWORD process_id = 0;
    const DWORD thread_id = GetWindowThreadProcessId(window, &process_id);
    if (!thread_id || process_id != GetCurrentProcessId()) return false;

    mouse_window = window;
    logical_width.store(game_width, std::memory_order_relaxed);
    logical_height.store(game_height, std::memory_order_relaxed);
    render_width.store(game_render_width, std::memory_order_relaxed);
    render_height.store(game_render_height, std::memory_order_relaxed);
    mouse_message_hook = SetWindowsHookExW(WH_GETMESSAGE, mouse_message_proc, nullptr, thread_id);
    if (mouse_message_hook) return true;

    mouse_window = nullptr;
    logical_width.store(0, std::memory_order_relaxed);
    logical_height.store(0, std::memory_order_relaxed);
    render_width.store(0, std::memory_order_relaxed);
    render_height.store(0, std::memory_order_relaxed);
    return false;
}

void update_mouse_input_transform(unsigned width, unsigned height, unsigned game_render_width,
    unsigned game_render_height) noexcept {
    logical_width.store(width, std::memory_order_relaxed);
    logical_height.store(height, std::memory_order_relaxed);
    render_width.store(game_render_width, std::memory_order_relaxed);
    render_height.store(game_render_height, std::memory_order_relaxed);
}

void remove_mouse_input_transform() noexcept {
    if (mouse_message_hook) UnhookWindowsHookEx(mouse_message_hook);
    mouse_message_hook = nullptr;
    mouse_window = nullptr;
    set_mouse_input_layout({}, ui_scale_unit);
    logical_width.store(0, std::memory_order_relaxed);
    logical_height.store(0, std::memory_order_relaxed);
    render_width.store(0, std::memory_order_relaxed);
    render_height.store(0, std::memory_order_relaxed);
}

bool map_game_point_to_client(int& x, int& y) noexcept {
    RECT client{};
    if (!mouse_window || !GetClientRect(mouse_window, &client)) return false;
    CoordinateChain chain;
    if (!make_chain(static_cast<unsigned>(client.right - client.left),
        static_cast<unsigned>(client.bottom - client.top), chain)) return false;
    const Rect render = chain.logical_to_render.map({static_cast<float>(x), static_cast<float>(y),
        static_cast<float>(x) + 1.0f, static_cast<float>(y) + 1.0f});
    float canvas_x = 0.0f, canvas_y = 0.0f;
    if (!chain.layout.to_canvas((render.left + render.right) * 0.5f, (render.top + render.bottom) * 0.5f,
        canvas_x, canvas_y)) return false;
    const Rect mapped = chain.canvas_to_client.map({canvas_x, canvas_y, canvas_x, canvas_y});
    x = static_cast<int>(std::floor(mapped.left));
    y = static_cast<int>(std::floor(mapped.top));
    return true;
}

void set_mouse_input_layout(const PresentFrame& frame, unsigned ui_scale) noexcept {
    const unsigned scale = ui_scale ? ui_scale : sgl::ui_scale_unit;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(layout_mutex);
        changed = !same_frame(present_frame, frame) || present_ui_scale != scale;
        present_frame = frame;
        present_ui_scale = scale;
    }
    if (changed) repeat_mouse_position();
}

}
