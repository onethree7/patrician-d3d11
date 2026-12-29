#pragma once

#include "compositor.hpp"
#include "display_config.hpp"
#include "fps_overlay.hpp"
#include "nis_scaler.hpp"
#include "present_layout.hpp"
#include <array>
#include <dxgi.h>

namespace sgl {

struct ScreenTransform;

// Client size for a windowed render size: the render size when it fits, otherwise the largest
// aspect-correct size within the available client area. Returns {0, 0} when nothing fits.
SIZE fit_windowed_client(UINT render_width, UINT render_height, LONG available_width, LONG available_height) noexcept;

// The game windows of a frame whose draws were all repeated on a coverage texture (memory_texture: window coverage),
// as render-surface rectangles, and that texture.
struct WindowCoverage {
    ID3D11ShaderResourceView* view = nullptr;
    std::array<RECT, max_present_windows> windows{};
    std::size_t count = 0;
};

class Presentation {
public:
    Presentation() = default;
    ~Presentation() noexcept;
    Presentation(const Presentation&) = delete;
    Presentation& operator=(const Presentation&) = delete;

    HRESULT initialize(ID3D11Device* device, HWND window, UINT width, UINT height,
        DisplayMode mode = DisplayMode::Borderless) noexcept;
    HRESULT initialize_configured(ID3D11Device* device, HWND window, const std::filesystem::path& path, std::string& error);
    HRESULT set_render_size(UINT width, UINT height) noexcept { return set_render_size(width, height, ui_scale_); }
    // Changes the game image size together with the ui scale it is laid out for; on failure both keep their values.
    HRESULT set_render_size(UINT width, UINT height, unsigned ui_scale) noexcept;
    void close() noexcept;
    HRESULT draw(ID3D11DeviceContext* context, Compositor& compositor, ID3D11ShaderResourceView* source,
        Rect source_rect, Rect render_rect, const PresentFrame& frame = {}, const WindowCoverage& coverage = {}) noexcept;
    // Drops the saved game view that menus are shown on (for menus that are not opened from a game).
    void forget_game_frame() noexcept;
    HRESULT present(const FrameCounters& counters = {}) noexcept;
    ID3D11Texture2D* back_buffer() const noexcept { return back_buffer_.Get(); }
    DisplaySize render_size() const noexcept { return {render_width_, render_height_}; }
    DisplaySize output_size() const noexcept { return {output_width_, output_height_}; }
    unsigned ui_scale() const noexcept { return ui_scale_; }
    DisplayMode display_mode() const noexcept { return mode_; }
    bool smooth_ships() const noexcept { return smooth_ships_; }
    unsigned max_fps() const noexcept { return max_fps_; }
    void set_show_fps(unsigned show) noexcept { show_fps_ = show; fps_overlay_.reset(); }
    const FpsOverlay& fps_overlay() const noexcept { return fps_overlay_; }

private:
    static LRESULT CALLBACK window_subclass_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR subclass_id, DWORD_PTR reference_data) noexcept;
    HRESULT create_back_buffer() noexcept;
    void toggle_display_mode() noexcept;
    HRESULT sync_buffers() noexcept;
    HRESULT draw_layout(ID3D11DeviceContext* context, Compositor& compositor, ID3D11ShaderResourceView* source,
        const PresentLayout& layout, const ScreenTransform& transform, PresentView view,
        const WindowCoverage& coverage) noexcept;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> back_buffer_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target_;
    // The last presented ScaledSidebar frame, the background of menus opened over the game.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> game_frame_;
    // The source pixels of each enlarged region, in a texture of exactly their size: filtering at the region's edges
    // then repeats its own edge pixels instead of reading the game surface beside it.
    struct RegionCopy {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        UINT width = 0, height = 0;
    };
    std::array<RegionCopy, std::tuple_size_v<decltype(PresentLayout::regions)>> region_copies_;
    HRESULT copy_region(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source, std::size_t index,
        RECT pixels, ID3D11ShaderResourceView*& copy) noexcept;
    // The sidebar's pixels (its region copy) from the last frame without a popup reaching into it. The game draws such
    // a popup (a trade route's city list) over the sidebar too, where the sidebar's enlargement would show it beside
    // the enlarged popup; its place in the sidebar is shown from here instead.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> sidebar_backdrop_;
    void hide_popups_in_sidebar(ID3D11DeviceContext* context, const PresentLayout& layout, const RECT& sidebar) noexcept;
    // Over an enlarged window, the view at native size where the window covers nothing (memory_texture: window
    // coverage).
    Microsoft::WRL::ComPtr<ID3D11VertexShader> margin_vertex_shader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> margin_pixel_shader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> margin_constants_;
    // The output after the view and the bars are drawn, before any enlarged window.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> margin_backdrop_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> margin_backdrop_view_;
    HRESULT ensure_margin_backdrop() noexcept;
    HRESULT draw_window_margins(ID3D11DeviceContext* context, Compositor& compositor,
        ID3D11ShaderResourceView* coverage, const RECT& dest, const PresentRegion& window, const PresentRegion& view,
        const ScreenTransform& transform) noexcept;
    UINT render_width_ = 0;
    UINT render_height_ = 0;
    UINT output_width_ = 0;
    UINT output_height_ = 0;
    HWND window_ = nullptr;
    RECT output_rect_{};
    LONG_PTR original_style_ = 0;
    LONG_PTR original_extended_style_ = 0;
    RECT original_window_rect_{};
    DisplayMode mode_ = DisplayMode::Borderless;
    bool window_subclassed_ = false;
    bool original_window_state_saved_ = false;
    bool window_change_in_progress_ = false;
    int revealed_cursor_count_ = 0;
    unsigned max_fps_ = DisplayConfig{}.max_fps;
    bool smooth_ships_ = DisplayConfig{}.smooth_ships;
    bool vsync_ = DisplayConfig{}.vsync;
    bool allow_tearing_ = false;
    unsigned show_fps_ = 0;
    unsigned ui_scale_ = ui_scale_unit;
    Upscaler upscaler_ = Upscaler::PresentSharp;
    NisScaler nis_scaler_;
    FpsOverlay fps_overlay_;
};

}
