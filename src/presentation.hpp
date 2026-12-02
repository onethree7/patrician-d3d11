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

class Presentation {
public:
    Presentation() = default;
    ~Presentation() noexcept;
    Presentation(const Presentation&) = delete;
    Presentation& operator=(const Presentation&) = delete;

    HRESULT initialize(ID3D11Device* device, HWND window, UINT width, UINT height,
        DisplayMode mode = DisplayMode::Borderless) noexcept;
    HRESULT initialize_configured(ID3D11Device* device, HWND window, const std::filesystem::path& path, std::string& error);
    HRESULT set_render_size(UINT width, UINT height) noexcept;
    void close() noexcept;
    HRESULT draw(ID3D11DeviceContext* context, Compositor& compositor, ID3D11ShaderResourceView* source,
        Rect source_rect, Rect render_rect, const PresentFrame& frame = {}) noexcept;
    // Drops the saved game view that menus are shown on (for menus that are not opened from a game).
    void forget_game_frame() noexcept;
    HRESULT present(const FrameCounters& counters = {}) noexcept;
    ID3D11Texture2D* back_buffer() const noexcept { return back_buffer_.Get(); }
    DisplaySize render_size() const noexcept { return {render_width_, render_height_}; }
    DisplaySize output_size() const noexcept { return {output_width_, output_height_}; }
    unsigned ui_scale() const noexcept { return ui_scale_; }
    DisplayMode display_mode() const noexcept { return mode_; }
    std::optional<unsigned> max_fps() const noexcept { return max_fps_; }
    void set_show_fps(unsigned show) noexcept { show_fps_ = show; fps_overlay_.reset(); }
    const FpsOverlay& fps_overlay() const noexcept { return fps_overlay_; }

private:
    static LRESULT CALLBACK window_subclass_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR subclass_id, DWORD_PTR reference_data) noexcept;
    HRESULT create_back_buffer() noexcept;
    HRESULT sync_windowed_buffers() noexcept;
    HRESULT draw_layout(ID3D11DeviceContext* context, Compositor& compositor, ID3D11ShaderResourceView* source,
        const PresentLayout& layout, const ScreenTransform& transform, PresentView view) noexcept;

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
    // Game windows are drawn once and then left out of the view's redraws, so their transparent parts (the ragged
    // edges of a scroll) keep the view as it was when they opened. When a window first appears, the pixels under its
    // rectangle in the previous frame are kept; pixels of the window that still equal them are its transparent parts
    // and show the live view at native size instead of being enlarged.
    struct WindowBackground {
        RECT rect{};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    };
    Microsoft::WRL::ComPtr<ID3D11Texture2D> previous_surface_;
    std::array<WindowBackground, max_present_windows> window_backgrounds_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> margin_vertex_shader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> margin_pixel_shader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> margin_constants_;
    ID3D11ShaderResourceView* window_background(ID3D11DeviceContext* context, ID3D11Texture2D* surface,
        RECT rect, std::array<bool, max_present_windows>& used) noexcept;
    HRESULT draw_window_margins(ID3D11DeviceContext* context, Compositor& compositor, ID3D11ShaderResourceView* source,
        ID3D11ShaderResourceView* background, const PresentRegion& window, const PresentRegion& view) noexcept;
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
    std::optional<unsigned> max_fps_;
    bool vsync_ = true;
    bool allow_tearing_ = false;
    unsigned show_fps_ = 0;
    unsigned ui_scale_ = 1;
    Upscaler upscaler_ = Upscaler::PresentSharp;
    NisScaler nis_scaler_;
    FpsOverlay fps_overlay_;
};

}
