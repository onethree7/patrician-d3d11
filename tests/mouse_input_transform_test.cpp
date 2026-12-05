#include "mouse_input_transform.hpp"

#include <windows.h>

#include <array>

namespace {

bool retrieve(HWND window, UINT message_id, LPARAM coordinates, MSG& message) noexcept {
    if (!PostMessageW(window, message_id, message_id == WM_LBUTTONDOWN ? MK_LBUTTON : 0, coordinates))
        return false;
    return PeekMessageW(&message, window, 0, 0xffff, PM_REMOVE) != FALSE;
}

bool mapped(HWND window, UINT message_id, LPARAM coordinates, int expected_x, int expected_y) noexcept {
    MSG message{};
    return retrieve(window, message_id, coordinates, message) && message.message == message_id &&
        static_cast<short>(LOWORD(message.lParam)) == expected_x &&
        static_cast<short>(HIWORD(message.lParam)) == expected_y;
}

} // namespace

int wmain() {
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 2560, 1440,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 1;

    if (!sgl::install_mouse_input_transform(window, 1280, 1024, 800, 600)) {
        DestroyWindow(window);
        return 2;
    }

    MSG message{};
    const bool outside_down_retrieved = retrieve(window, WM_LBUTTONDOWN, MAKELPARAM(100, 720), message);
    const bool outside_down_blocked = outside_down_retrieved && message.message == WM_NULL &&
        message.wParam == 0 && message.lParam == 0;

    const bool outside_move_clamped = mapped(window, WM_MOUSEMOVE, MAKELPARAM(100, 720), 0, 300);
    const bool inside_down_mapped = mapped(window, WM_LBUTTONDOWN, MAKELPARAM(380, 720), 0, 300);
    const bool outside_up_clamped = mapped(window, WM_LBUTTONUP, MAKELPARAM(100, 720), 0, 300);

    struct Mode { unsigned width, height; int left, right, center_x, center_y; };
    constexpr std::array<Mode, 4> modes{{
        {1280, 1024, 380, 2179, 640, 512},
        {1600, 900, 0, 2559, 800, 450},
        {1920, 1080, 0, 2559, 960, 540},
        {2560, 1440, 0, 2559, 1280, 720},
    }};
    bool mode_edges_mapped = true;
    for (const auto& mode : modes) {
        sgl::update_mouse_input_transform(mode.width, mode.height, mode.width, mode.height);
        const bool center_mapped = mapped(window, WM_MOUSEMOVE, MAKELPARAM(1280, 720),
            mode.center_x, mode.center_y);
        const bool left_edge_mapped = mapped(window, WM_LBUTTONDOWN, MAKELPARAM(mode.left, 720),
            0, mode.center_y);
        const bool right_edge_mapped = mapped(window, WM_LBUTTONUP, MAKELPARAM(mode.right, 720),
            static_cast<int>(mode.width) - 1, mode.center_y);
        mode_edges_mapped = center_mapped && left_edge_mapped && right_edge_mapped && mode_edges_mapped;
    }

    sgl::update_mouse_input_transform(1280, 1024, 1280, 1024);
    const bool outside_drag_release_clamped = mapped(window, WM_LBUTTONUP, MAKELPARAM(100, 720), 0, 512);

    // ui_scale=2 at 2560x1440: a 2276x1398 game surface. The top bar's first 996 pixels and the sidebar's top 720
    // rows are doubled; the view is 1:1, 42 rows lower.
    sgl::update_mouse_input_transform(2276, 1398, 2276, 1398);
    sgl::set_mouse_input_layout({sgl::PresentView::ScaledSidebar}, 8);
    const bool scaled_sidebar_mapped =
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(100, 700), 100, 658) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(1991, 1439), 1991, 1397) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(1000, 50), 500, 25) &&
        mapped(window, WM_LBUTTONDOWN, MAKELPARAM(1992, 0), 1992, 0) &&
        mapped(window, WM_LBUTTONUP, MAKELPARAM(2000, 600), 1996, 300) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(2559, 1439), 2275, 719);
    int sidebar_x = 2000, sidebar_y = 300, view_x = 100, view_y = 658;
    const bool points_to_client = sgl::map_game_point_to_client(sidebar_x, sidebar_y) &&
        sidebar_x == 2009 && sidebar_y == 601 && sgl::map_game_point_to_client(view_x, view_y) &&
        view_x == 100 && view_y == 700;
    // A window in the view (here 400x300 at 500,442) is doubled in place: centred, inside the view below the bar.
    sgl::PresentFrame with_window{sgl::PresentView::ScaledSidebar};
    with_window.windows[0] = {500, 442, 900, 742};
    with_window.window_count = 1;
    sgl::set_mouse_input_layout(with_window, 8);
    const bool window_mapped = mapped(window, WM_LBUTTONDOWN, MAKELPARAM(300, 334), 500, 442) &&
        mapped(window, WM_LBUTTONUP, MAKELPARAM(1099, 933), 899, 741) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(299, 334), 299, 292);
    // A full-screen view without the sidebar is stretched across the canvas.
    sgl::set_mouse_input_layout({sgl::PresentView::Fill}, 8);
    const bool fill_mapped = mapped(window, WM_MOUSEMOVE, MAKELPARAM(2559, 720), 2275, 699) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(0, 0), 0, 0);
    // A classic menu is fitted to the display; outside it, presses are dropped and moves are clamped.
    sgl::update_mouse_input_transform(800, 600, 2276, 1398);
    sgl::PresentFrame menu{sgl::PresentView::Menu};
    menu.logical = {800, 600};
    sgl::set_mouse_input_layout(menu, 8);
    MSG beside_menu{};
    const bool menu_mapped = mapped(window, WM_MOUSEMOVE, MAKELPARAM(320, 0), 0, 0) &&
        mapped(window, WM_LBUTTONDOWN, MAKELPARAM(2239, 1439), 799, 599) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(100, 720), 0, 300) &&
        retrieve(window, WM_LBUTTONDOWN, MAKELPARAM(100, 720), beside_menu) && beside_menu.message == WM_NULL;

    // ui_scale=1.5 at 2560x1440: a 2418x1419 game surface. The top bar's first 1422 pixels fill the view's 2134
    // pixels and 63 rows; the sidebar's 284 columns fill 426, its top 960 rows the canvas height; the view is 21
    // rows lower.
    sgl::update_mouse_input_transform(2418, 1419, 2418, 1419);
    sgl::set_mouse_input_layout({sgl::PresentView::ScaledSidebar}, 6);
    const bool fractional_scale_mapped =
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(100, 700), 100, 679) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(1000, 50), 666, 33) &&
        mapped(window, WM_MOUSEMOVE, MAKELPARAM(2559, 1439), 2417, 959);

    // A sidebar dropdown reaching from the view into the sidebar (220x566 at 1970,444) grows by 1.5 over both:
    // centred on its place 21 rows lower, to 1915,324-2245,1173.
    sgl::PresentFrame with_popup{sgl::PresentView::ScaledSidebar};
    with_popup.windows[0] = {1970, 444, 2190, 1010};
    with_popup.window_count = 1;
    sgl::set_mouse_input_layout(with_popup, 6);
    const bool sidebar_popup_mapped = mapped(window, WM_LBUTTONDOWN, MAKELPARAM(1915, 324), 1970, 444) &&
        mapped(window, WM_LBUTTONUP, MAKELPARAM(2244, 1172), 2189, 1009);
    // Every window slot taken: the top bar, the view, the sidebar and eight windows.
    sgl::PresentFrame full{sgl::PresentView::ScaledSidebar};
    for (std::size_t index = 0; index < sgl::max_present_windows; ++index) {
        const LONG left = 10 + static_cast<LONG>(index) * 200;
        full.windows[index] = {left, 100, left + 100, 200};
    }
    full.window_count = sgl::max_present_windows;
    sgl::PresentLayout full_layout;
    const bool all_windows_laid_out = sgl::PresentLayout::create(full, {2418, 1419}, 6, full_layout) &&
        full_layout.count == sgl::max_present_regions;

    sgl::remove_mouse_input_transform();
    DestroyWindow(window);

    return outside_down_blocked && outside_move_clamped && inside_down_mapped && outside_up_clamped &&
        mode_edges_mapped && outside_drag_release_clamped && scaled_sidebar_mapped && points_to_client &&
        window_mapped && fill_mapped && menu_mapped && fractional_scale_mapped && sidebar_popup_mapped &&
        all_windows_laid_out ? 0 : 3;
}
