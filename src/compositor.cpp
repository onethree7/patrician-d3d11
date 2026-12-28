#include "compositor.hpp"

#include "shaders/compositor_shaders.hpp"
#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <cstring>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace {
// Color key value for draws without a key. The game keys on magenta, so the value never collides with a real key.
constexpr std::uint32_t no_color_key = 0xffffffffu;

struct alignas(16) Geometry {
    float destination[4];
    float source_uv[4];
    float output_size[2];
    float source_origin[2];
    std::uint32_t color_key;
    std::uint32_t fixed_sampling;
    std::uint32_t fixed_origin[2];
    std::uint32_t fixed_step[2];
    float fractional_step[2];
    float modulation_color[4];
    std::int32_t clip[4];
};

static_assert(sizeof(Geometry) == 112);

struct WaterConstants {
    std::int32_t area[4];
    std::int32_t limit[4];
    std::int32_t output[4];
};

static_assert(sizeof(WaterConstants) == 48);

bool valid_rect(sgl::Rect rect) noexcept {
    return std::isfinite(rect.left) && std::isfinite(rect.top) &&
        std::isfinite(rect.right) && std::isfinite(rect.bottom) &&
        rect.left < rect.right && rect.top < rect.bottom;
}

}

namespace sgl {

HRESULT Compositor::initialize(ID3D11Device* device) noexcept {
    renderer_state_context_ = nullptr;
    renderer_pixel_shader_ = nullptr;
    if (!device) return E_INVALIDARG;
    ComPtr<ID3D11VertexShader> vertex_shader;
    ComPtr<ID3D11PixelShader> pixel_shader;
    ComPtr<ID3D11PixelShader> keyed_pixel_shader;
    ComPtr<ID3D11PixelShader> alpha_pixel_shader;
    ComPtr<ID3D11PixelShader> multiply_pixel_shader;
    ComPtr<ID3D11PixelShader> multiply_modulated_pixel_shader;
    ComPtr<ID3D11PixelShader> multiply2_pixel_shader;
    ComPtr<ID3D11PixelShader> fill_alpha_pixel_shader;
    ComPtr<ID3D11PixelShader> additive_pixel_shader;
    ComPtr<ID3D11PixelShader> additive_modulated_pixel_shader;
    ComPtr<ID3D11PixelShader> indexed_shader;
    ComPtr<ID3D11PixelShader> keyed_indexed_shader;
    ComPtr<ID3D11PixelShader> alpha_indexed_shader;
    ComPtr<ID3D11PixelShader> multiply_indexed_shader;
    ComPtr<ID3D11PixelShader> multiply_modulated_indexed_shader;
    ComPtr<ID3D11PixelShader> additive_indexed_shader;
    ComPtr<ID3D11PixelShader> additive_modulated_indexed_shader;
    ComPtr<ID3D11PixelShader> alpha_masked_indexed_shader;
    ComPtr<ID3D11InputLayout> input_layout;
    ComPtr<ID3D11SamplerState> sampler_state;
    ComPtr<ID3D11SamplerState> present_sampler_state;
    ComPtr<ID3D11RasterizerState> rasterizer_state;
    HRESULT result = device->CreateVertexShader(compositor_vertex_main, sizeof(compositor_vertex_main),
        nullptr, &vertex_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_indexed_main, sizeof(compositor_indexed_main),
        nullptr, &indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_keyed_indexed_main, sizeof(compositor_keyed_indexed_main),
        nullptr, &keyed_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_alpha_indexed_main, sizeof(compositor_alpha_indexed_main),
        nullptr, &alpha_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_multiply_indexed_main, sizeof(compositor_multiply_indexed_main),
        nullptr, &multiply_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_multiply_modulated_indexed_main, sizeof(compositor_multiply_modulated_indexed_main),
        nullptr, &multiply_modulated_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_additive_indexed_main, sizeof(compositor_additive_indexed_main),
        nullptr, &additive_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_additive_modulated_indexed_main, sizeof(compositor_additive_modulated_indexed_main),
        nullptr, &additive_modulated_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_alpha_masked_indexed_main, sizeof(compositor_alpha_masked_indexed_main),
        nullptr, &alpha_masked_indexed_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_pixel_main, sizeof(compositor_pixel_main),
        nullptr, &pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_keyed_pixel_main, sizeof(compositor_keyed_pixel_main),
        nullptr, &keyed_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_alpha_pixel_main, sizeof(compositor_alpha_pixel_main),
        nullptr, &alpha_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_multiply_pixel_main, sizeof(compositor_multiply_pixel_main),
        nullptr, &multiply_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_multiply_modulated_pixel_main, sizeof(compositor_multiply_modulated_pixel_main),
        nullptr, &multiply_modulated_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_multiply2_pixel_main, sizeof(compositor_multiply2_pixel_main),
        nullptr, &multiply2_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_fill_alpha_pixel_main, sizeof(compositor_fill_alpha_pixel_main),
        nullptr, &fill_alpha_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_additive_pixel_main, sizeof(compositor_additive_pixel_main),
        nullptr, &additive_pixel_shader);
    if (FAILED(result)) return result;
    result = device->CreatePixelShader(compositor_additive_modulated_pixel_main, sizeof(compositor_additive_modulated_pixel_main),
        nullptr, &additive_modulated_pixel_shader);
    if (FAILED(result)) return result;
    // The instance attributes of vertex_main, laid out as Geometry.
    const D3D11_INPUT_ELEMENT_DESC instance_elements[] = {
        {"DESTINATION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Geometry, destination), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"SOURCE_UV", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Geometry, source_uv), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"OUTPUT_SIZE", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Geometry, output_size), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"SOURCE_ORIGIN", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Geometry, source_origin), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"COLOR_KEY", 0, DXGI_FORMAT_R32_UINT, 0, offsetof(Geometry, color_key), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"FIXED_SAMPLING", 0, DXGI_FORMAT_R32_UINT, 0, offsetof(Geometry, fixed_sampling), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"FIXED_ORIGIN", 0, DXGI_FORMAT_R32G32_UINT, 0, offsetof(Geometry, fixed_origin), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"FIXED_STEP", 0, DXGI_FORMAT_R32G32_UINT, 0, offsetof(Geometry, fixed_step), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"FRACTIONAL_STEP", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Geometry, fractional_step), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"MODULATION_COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Geometry, modulation_color), D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"CLIP", 0, DXGI_FORMAT_R32G32B32A32_SINT, 0, offsetof(Geometry, clip), D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    result = device->CreateInputLayout(instance_elements, static_cast<UINT>(std::size(instance_elements)),
        compositor_vertex_main, sizeof(compositor_vertex_main), &input_layout);
    if (FAILED(result)) return result;
    D3D11_BUFFER_DESC buffer = {};
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    result = device->CreateSamplerState(&sampler, &sampler_state);
    if (FAILED(result)) return result;
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    result = device->CreateSamplerState(&sampler, &present_sampler_state);
    if (FAILED(result)) return result;
    D3D11_RASTERIZER_DESC rasterizer = {};
    rasterizer.FillMode = D3D11_FILL_SOLID;
    rasterizer.CullMode = D3D11_CULL_NONE;
    rasterizer.DepthClipEnable = TRUE;
    rasterizer.ScissorEnable = TRUE;
    result = device->CreateRasterizerState(&rasterizer, &rasterizer_state);
    if (FAILED(result)) return result;
    ComPtr<ID3D11VertexShader> water_vertex_shader;
    ComPtr<ID3D11PixelShader> water_pixel_shaders[4];
    ComPtr<ID3D11BlendState> water_blend_state;
    ComPtr<ID3D11Buffer> water_constants;
    result = device->CreateVertexShader(water_vertex, sizeof(water_vertex), nullptr, &water_vertex_shader);
    if (FAILED(result)) return result;
    const struct { const BYTE* code; SIZE_T size; } water_pixel_code[4] = {{water_order, sizeof(water_order)},
        {water_start, sizeof(water_start)}, {water_jump, sizeof(water_jump)}, {water_finish, sizeof(water_finish)}};
    for (int index = 0; index < 4; ++index) {
        result = device->CreatePixelShader(water_pixel_code[index].code, water_pixel_code[index].size, nullptr,
            &water_pixel_shaders[index]);
        if (FAILED(result)) return result;
    }
    // The effect replaces the color channels and keeps the target alpha.
    D3D11_BLEND_DESC water_blend = {};
    water_blend.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    result = device->CreateBlendState(&water_blend, &water_blend_state);
    if (FAILED(result)) return result;
    buffer = {};
    buffer.ByteWidth = sizeof(WaterConstants);
    buffer.Usage = D3D11_USAGE_DYNAMIC;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    result = device->CreateBuffer(&buffer, nullptr, &water_constants);
    if (FAILED(result)) return result;
    // Every object above exists. They are stored together and never reset one by one, so a non-null device_ means the
    // whole pipeline is ready: prepare and draw_water check only device_. Keep it that way when adding objects.
    device_ = device;
    water_vertex_shader_ = water_vertex_shader;
    water_order_shader_ = water_pixel_shaders[0];
    water_start_shader_ = water_pixel_shaders[1];
    water_jump_shader_ = water_pixel_shaders[2];
    water_finish_shader_ = water_pixel_shaders[3];
    water_blend_state_ = water_blend_state;
    water_constants_ = water_constants;
    water_tiles_.Reset();
    water_tiles_view_.Reset();
    water_tile_capacity_ = 0;
    water_area_ = {};
    vertex_shader_ = vertex_shader;
    pixel_shader_ = pixel_shader;
    keyed_pixel_shader_ = keyed_pixel_shader;
    alpha_pixel_shader_ = alpha_pixel_shader;
    multiply_pixel_shader_ = multiply_pixel_shader;
    multiply_modulated_pixel_shader_ = multiply_modulated_pixel_shader;
    multiply2_pixel_shader_ = multiply2_pixel_shader;
    fill_alpha_pixel_shader_ = fill_alpha_pixel_shader;
    additive_pixel_shader_ = additive_pixel_shader;
    additive_modulated_pixel_shader_ = additive_modulated_pixel_shader;
    indexed_shader_ = indexed_shader;
    keyed_indexed_shader_ = keyed_indexed_shader;
    alpha_indexed_shader_ = alpha_indexed_shader;
    multiply_indexed_shader_ = multiply_indexed_shader;
    multiply_modulated_indexed_shader_ = multiply_modulated_indexed_shader;
    additive_indexed_shader_ = additive_indexed_shader;
    additive_modulated_indexed_shader_ = additive_modulated_indexed_shader;
    alpha_masked_indexed_shader_ = alpha_masked_indexed_shader;
    input_layout_ = input_layout;
    instances_.Reset();
    instance_capacity_ = instance_next_ = 0;
    sampler_ = sampler_state;
    present_sampler_ = present_sampler_state;
    rasterizer_ = rasterizer_state;
    return S_OK;
}

HRESULT Compositor::copy(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
    ID3D11ShaderResourceView* source, UINT target_width, UINT target_height,
    Rect source_rect, Rect destination_rect, RECT clip, Sampling sampling, std::optional<std::uint32_t> color_key,
    ID3D11ShaderResourceView* background, const char** failure_stage, std::uint32_t modulation_color,
    BlendMode blend) noexcept {
    return copy_impl(context, target, source, nullptr, nullptr, target_width, target_height, source_rect, destination_rect, clip,
        color_key, sampling, background, modulation_color, blend, failure_stage, nullptr);
}

HRESULT Compositor::copy_indexed(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
    ID3D11ShaderResourceView* indices, ID3D11ShaderResourceView* palette,
    UINT target_width, UINT target_height, Rect source_rect, Rect destination_rect, RECT clip,
    std::optional<std::uint32_t> color_key, Sampling sampling, const char** failure_stage,
    std::uint32_t modulation_color, ID3D11ShaderResourceView* background, BlendMode blend) noexcept {
    if (!palette) {
        if (failure_stage) *failure_stage = "compositor palette argument";
        return E_INVALIDARG;
    }
    return copy_impl(context, target, indices, palette, nullptr, target_width, target_height, source_rect, destination_rect, clip,
        color_key, sampling, background, modulation_color, blend, failure_stage, nullptr);
}

HRESULT Compositor::copy_masked_indexed(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
    ID3D11ShaderResourceView* indices, ID3D11ShaderResourceView* palette,
    ID3D11ShaderResourceView* mask, ID3D11ShaderResourceView* background,
    UINT target_width, UINT target_height, Rect source_rect, Rect destination_rect, RECT clip,
    std::uint32_t modulation_color, const char** failure_stage) noexcept {
    if (!palette || !mask || !background) {
        if (failure_stage) *failure_stage = "alpha mask arguments";
        return E_INVALIDARG;
    }
    return copy_impl(context, target, indices, palette, mask, target_width, target_height,
        source_rect, destination_rect, clip, std::nullopt, Sampling::SglFixedPoint,
        background, modulation_color, BlendMode::AlphaMask, failure_stage, nullptr);
}

HRESULT Compositor::copy_impl(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
    ID3D11ShaderResourceView* source, ID3D11ShaderResourceView* palette,
    ID3D11ShaderResourceView* mask,
    UINT target_width, UINT target_height, Rect source_rect, Rect destination_rect, RECT clip,
    std::optional<std::uint32_t> color_key, Sampling sampling, ID3D11ShaderResourceView* background,
    std::uint32_t modulation_color, BlendMode blend, const char** failure_stage,
    const RendererSource* renderer_source) noexcept {
    if (!renderer_source) invalidate_renderer_bindings();
    PreparedDraw prepared;
    const HRESULT result = prepare(context, target, source, palette, mask, target_width, target_height, source_rect,
        destination_rect, clip, color_key, sampling, background, modulation_color, blend, failure_stage,
        renderer_source, prepared);
    if (FAILED(result) || !prepared.visible) return result;
    record(context, prepared, renderer_source != nullptr);
    return S_OK;
}

HRESULT Compositor::prepare(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
    ID3D11ShaderResourceView* source, ID3D11ShaderResourceView* palette,
    ID3D11ShaderResourceView* mask,
    UINT target_width, UINT target_height, Rect source_rect, Rect destination_rect, RECT clip,
    std::optional<std::uint32_t> color_key, Sampling sampling, ID3D11ShaderResourceView* background,
    std::uint32_t modulation_color, BlendMode blend, const char** failure_stage,
    const RendererSource* renderer_source, PreparedDraw& prepared, const LineCoverage* line) noexcept {
    prepared.visible = false;
    const auto fail = [failure_stage](const char* stage, HRESULT result) {
        if (failure_stage) *failure_stage = stage;
        return result;
    };
    if (failure_stage) *failure_stage = "compositor parameter validation";
    // device_ stands for every pipeline object: initialize sets them all together (see there).
    if (!context || !target || !source || !device_ || !target_width || !target_height ||
        !valid_rect(source_rect) || !valid_rect(destination_rect)) return fail("compositor invalid/null inputs or rectangles", E_INVALIDARG);
    if (blend != BlendMode::Opaque && blend != BlendMode::Alpha && blend != BlendMode::Multiply &&
        blend != BlendMode::MultiplyModulated && blend != BlendMode::Multiply2 &&
        blend != BlendMode::Additive && blend != BlendMode::AdditiveModulated && blend != BlendMode::AlphaMask &&
        blend != BlendMode::FillAlpha)
        return fail("unsupported compositor blend mode", E_INVALIDARG);
    if (blend == BlendMode::FillAlpha && palette) return fail("fill blend requires a BGRA source", E_INVALIDARG);
    if ((blend == BlendMode::Opaque) != (background == nullptr) ||
        (blend != BlendMode::Opaque && color_key && !(palette && blend == BlendMode::Alpha)) ||
        (blend != BlendMode::Opaque && palette && blend != BlendMode::Alpha && blend != BlendMode::Multiply &&
            blend != BlendMode::MultiplyModulated && blend != BlendMode::Additive && blend != BlendMode::AdditiveModulated &&
            blend != BlendMode::AlphaMask) ||
        ((blend == BlendMode::AlphaMask) != (mask != nullptr)) ||
        (mask && !palette))
        return fail("incompatible blend, background, palette or color key", E_INVALIDARG);
    HRESULT result = S_OK;
    D3D11_TEXTURE2D_DESC texture_desc = {};
    D3D11_TEXTURE2D_DESC target_desc = {};
    ID3D11Resource* target_resource_identity = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC source_view = {};
    D3D11_RENDER_TARGET_VIEW_DESC target_view = {};
    if (renderer_source) {
        // SurfaceRenderer owns these views and verifies their dimensions when each surface is reused.
        if (!renderer_source->width || !renderer_source->height ||
            (renderer_source->format != DXGI_FORMAT_R8_UINT &&
                renderer_source->format != DXGI_FORMAT_B8G8R8A8_UNORM))
            return fail("invalid renderer-owned source metadata", E_INVALIDARG);
        texture_desc.Width = renderer_source->width;
        texture_desc.Height = renderer_source->height;
        texture_desc.Format = renderer_source->format;
        target_desc.Width = target_width;
        target_desc.Height = target_height;
        target_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        source_view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        source_view.Texture2D.MostDetailedMip = 0;
        source_view.Format = renderer_source->format;
        target_view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        target_view.Texture2D.MipSlice = 0;
        target_view.Format = target_desc.Format;
    } else {
        ComPtr<ID3D11Device> context_device;
        ComPtr<ID3D11Device> target_device;
        ComPtr<ID3D11Device> source_device;
        context->GetDevice(&context_device);
        target->GetDevice(&target_device);
        source->GetDevice(&source_device);
        if (context_device.Get() != device_.Get() || target_device.Get() != device_.Get() ||
            source_device.Get() != device_.Get()) return fail("compositor device mismatch", E_INVALIDARG);
        ComPtr<ID3D11Resource> source_resource;
        ComPtr<ID3D11Resource> target_resource;
        source->GetResource(&source_resource);
        target->GetResource(&target_resource);
        if (!source_resource || !target_resource || source_resource.Get() == target_resource.Get())
            return fail("compositor source/target resource identity", E_INVALIDARG);
        target_resource_identity = target_resource.Get();
        ComPtr<ID3D11Texture2D> texture;
        if (failure_stage) *failure_stage = "source texture query";
        result = source_resource.As(&texture);
        if (FAILED(result)) return fail("source texture query", result);
        ComPtr<ID3D11Texture2D> target_texture;
        if (failure_stage) *failure_stage = "target texture query";
        result = target_resource.As(&target_texture);
        if (FAILED(result)) return fail("target texture query", result);
        source->GetDesc(&source_view);
        target->GetDesc(&target_view);
        target_texture->GetDesc(&target_desc);
        texture->GetDesc(&texture_desc);
    }
    if (source_view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
        source_view.Texture2D.MostDetailedMip != 0 ||
        target_view.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D ||
        target_view.Texture2D.MipSlice != 0) return fail("unsupported SRV/RTV view", E_NOTIMPL);
    if (palette) {
        if (source_view.Format != DXGI_FORMAT_R8_UINT) return fail("unsupported indexed source format", E_NOTIMPL);
        if (!renderer_source) {
            ComPtr<ID3D11Device> palette_device;
            palette->GetDevice(&palette_device);
            if (palette_device.Get() != device_.Get()) return fail("palette device mismatch", E_INVALIDARG);
            D3D11_SHADER_RESOURCE_VIEW_DESC palette_view = {};
            palette->GetDesc(&palette_view);
            if (palette_view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
                palette_view.Texture2D.MostDetailedMip != 0 ||
                (palette_view.Format != DXGI_FORMAT_R8G8B8A8_UNORM && palette_view.Format != DXGI_FORMAT_B8G8R8A8_UNORM))
                return fail("unsupported palette view", E_NOTIMPL);
            ComPtr<ID3D11Resource> palette_resource;
            palette->GetResource(&palette_resource);
            if (!palette_resource || palette_resource.Get() == target_resource_identity)
                return fail("palette/target resource identity", E_INVALIDARG);
            ComPtr<ID3D11Texture2D> palette_texture;
            result = palette_resource.As(&palette_texture);
            if (FAILED(result)) return fail("palette texture query", result);
            D3D11_TEXTURE2D_DESC palette_desc = {};
            palette_texture->GetDesc(&palette_desc);
            if (palette_desc.Width != 256 || palette_desc.Height != 1) return fail("palette texture dimensions", E_INVALIDARG);
        }
    } else if (source_view.Format != DXGI_FORMAT_R8G8B8A8_UNORM && source_view.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
        return fail("unsupported BGRA source format", E_NOTIMPL);
    if (target_view.Format != DXGI_FORMAT_R8G8B8A8_UNORM && target_view.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
        return fail("unsupported target format", E_NOTIMPL);
    if (target_width != target_desc.Width || target_height != target_desc.Height)
        return fail("target dimensions do not match texture", E_INVALIDARG);
    if (background && !renderer_source) {
        ComPtr<ID3D11Device> background_device;
        background->GetDevice(&background_device);
        ComPtr<ID3D11Resource> resource;
        background->GetResource(&resource);
        ComPtr<ID3D11Texture2D> image;
        if (background_device.Get() != device_.Get() || !resource || resource.Get() == target_resource_identity ||
            FAILED(resource.As(&image))) return fail("background resource validation", E_INVALIDARG);
        D3D11_TEXTURE2D_DESC desc = {};
        image->GetDesc(&desc);
        if (desc.Width != target_width || desc.Height != target_height || desc.Format != target_desc.Format)
            return fail("background texture dimensions/format", E_INVALIDARG);
    }
    if (mask && !renderer_source) {
        D3D11_SHADER_RESOURCE_VIEW_DESC mask_view = {};
        mask->GetDesc(&mask_view);
        ComPtr<ID3D11Device> mask_device;
        ComPtr<ID3D11Resource> mask_resource;
        mask->GetDevice(&mask_device);
        mask->GetResource(&mask_resource);
        ComPtr<ID3D11Texture2D> mask_texture;
        if (mask_device.Get() != device_.Get() || !mask_resource || mask_resource.Get() == target_resource_identity ||
            mask_view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D ||
            mask_view.Texture2D.MostDetailedMip != 0 || mask_view.Format != DXGI_FORMAT_R8_UINT ||
            FAILED(mask_resource.As(&mask_texture)))
            return fail("unsupported alpha mask view", E_INVALIDARG);
        D3D11_TEXTURE2D_DESC mask_desc = {};
        mask_texture->GetDesc(&mask_desc);
        if (mask_desc.Width != texture_desc.Width || mask_desc.Height != texture_desc.Height)
            return fail("alpha mask dimensions do not match source", E_INVALIDARG);
    }
    if (source_rect.left < 0 || source_rect.top < 0 ||
        source_rect.right > static_cast<float>(texture_desc.Width) ||
        source_rect.bottom > static_cast<float>(texture_desc.Height)) return fail("source rectangle outside texture", E_INVALIDARG);
    UINT fixed_origin[2] = {};
    UINT fixed_step[2] = {};
    float fractional_step[2] = {};
    std::uint32_t fixed_sampling = 0;
    float sample_origin[2] = {source_rect.left, source_rect.top};
    if (sampling == Sampling::PresentSharp || sampling == Sampling::Smooth) {
        if (palette || mask) return fail("present sampling requires a BGRA source", E_NOTIMPL);
        fixed_sampling = sampling == Sampling::PresentSharp ? 4 : 6;
    } else if (sampling == Sampling::Subpixel) {
        const float extent[2] = {destination_rect.right - destination_rect.left, destination_rect.bottom - destination_rect.top};
        const float source_extent[2] = {source_rect.right - source_rect.left, source_rect.bottom - source_rect.top};
        if (palette || mask || blend != BlendMode::Alpha) return fail("subpixel sampling requires an alpha-blended BGRA source", E_NOTIMPL);
        if (std::floor(source_rect.left) != source_rect.left || std::floor(source_rect.top) != source_rect.top ||
            std::floor(source_extent[0]) != source_extent[0] || std::floor(source_extent[1]) != source_extent[1] ||
            (!(source_extent[0] == 1 && source_extent[1] == 1) && (std::abs(extent[0] - source_extent[0]) > 0.01f ||
                std::abs(extent[1] - source_extent[1]) > 0.01f)))
            return fail("subpixel sampling requires an unscaled whole source rectangle", E_INVALIDARG);
        fixed_sampling = 7;
        // The quad covers every pixel the moved image touches; the shader works relative to the image's own corner.
        const Rect covered{std::floor(destination_rect.left), std::floor(destination_rect.top),
            std::ceil(destination_rect.right), std::ceil(destination_rect.bottom)};
        sample_origin[0] = covered.left - destination_rect.left;
        sample_origin[1] = covered.top - destination_rect.top;
        for (unsigned axis = 0; axis < 2; ++axis) {
            fixed_origin[axis] = static_cast<UINT>(axis ? source_rect.top : source_rect.left);
            fixed_step[axis] = static_cast<UINT>(source_extent[axis]);
            fractional_step[axis] = std::round(extent[axis]);
        }
        destination_rect = covered;
    } else if (sampling == Sampling::SglFixedPoint || sampling == Sampling::SglBilinear) {
        const float source_values[] = {source_rect.left, source_rect.top, source_rect.right, source_rect.bottom};
        for (float value : source_values) {
            if (value < 0 || value > 65535)
                return fail("out-of-range SGL source rectangle", E_INVALIDARG);
        }
        const float destination_values[] = {destination_rect.left, destination_rect.top,
            destination_rect.right, destination_rect.bottom};
        bool fractional_destination = false;
        for (float value : destination_values) {
            if (value < -65535 || value > 65535)
                return fail("out-of-range SGL destination rectangle", E_INVALIDARG);
            fractional_destination |= std::floor(value) != value;
        }
        const float source_width = source_rect.right - source_rect.left;
        const float source_height = source_rect.bottom - source_rect.top;
        const float destination_width = destination_rect.right - destination_rect.left;
        const float destination_height = destination_rect.bottom - destination_rect.top;
        if (source_width > 65535 || source_height > 65535 || destination_width > 65535 || destination_height > 65535)
            return fail("SGL fixed rectangle extent out of range", E_INVALIDARG);
        fixed_origin[0] = static_cast<UINT>(std::floor(source_rect.left));
        fixed_origin[1] = static_cast<UINT>(std::floor(source_rect.top));
        const bool fractional_source = std::floor(source_rect.left) != source_rect.left ||
            std::floor(source_rect.top) != source_rect.top || std::floor(source_rect.right) != source_rect.right ||
            std::floor(source_rect.bottom) != source_rect.bottom;
        if (sampling == Sampling::SglBilinear && (palette || fractional_source || fractional_destination))
            return fail("SGL bilinear sampling requires integral BGRA rectangles", E_NOTIMPL);
        if (fractional_source || fractional_destination) {
            fixed_sampling = 2;
            fractional_step[0] = source_width / destination_width;
            fractional_step[1] = source_height / destination_height;
        } else {
            fixed_sampling = 1;
            fixed_step[0] = (static_cast<UINT>(source_width) << 16) / static_cast<UINT>(destination_width);
            fixed_step[1] = (static_cast<UINT>(source_height) << 16) / static_cast<UINT>(destination_height);
            if (sampling == Sampling::SglBilinear) {
                fixed_sampling = 3;
                sample_origin[0] = std::max({destination_rect.left, static_cast<float>(clip.left), 0.0f});
                sample_origin[1] = std::max({destination_rect.top, static_cast<float>(clip.top), 0.0f});
                const float destination_origin[] = {destination_rect.left, destination_rect.top};
                for (unsigned axis = 0; axis < 2; ++axis) {
                    const auto skipped = static_cast<UINT>(sample_origin[axis] - destination_origin[axis]);
                    fixed_origin[axis] = ((fixed_origin[axis] << 16) + skipped * fixed_step[axis] +
                        (fixed_step[axis] >> 1)) >> 1;
                    fixed_step[axis] >>= 1;
                }
            }
        }
    }
    clip.left = std::max<LONG>(clip.left, 0);
    clip.top = std::max<LONG>(clip.top, 0);
    clip.right = std::min<LONG>(clip.right, static_cast<LONG>(target_width));
    clip.bottom = std::min<LONG>(clip.bottom, static_cast<LONG>(target_height));
    if (clip.left >= clip.right || clip.top >= clip.bottom) return S_OK;
    const float width = static_cast<float>(texture_desc.Width);
    const float height = static_cast<float>(texture_desc.Height);
    const float modulation[4] = {
        static_cast<float>((modulation_color >> 16) & 0xff) / 255.0f,
        static_cast<float>((modulation_color >> 8) & 0xff) / 255.0f,
        static_cast<float>(modulation_color & 0xff) / 255.0f,
        static_cast<float>((modulation_color >> 24) & 0xff) / 255.0f,
    };
    if (line) {
        fixed_sampling = 5;
        fixed_origin[0] = line->advances;
        fixed_origin[1] = (line->steep ? 1u : 0u) | (line->reverse_major ? 2u : 0u) |
            (line->reverse_minor ? 4u : 0u);
    }
    const Geometry geometry = {
        {destination_rect.left, destination_rect.top, destination_rect.right, destination_rect.bottom},
        {source_rect.left / width, source_rect.top / height, source_rect.right / width, source_rect.bottom / height},
        {static_cast<float>(target_width), static_cast<float>(target_height)}, {sample_origin[0], sample_origin[1]},
        !palette && blend == BlendMode::Alpha ? 1u : color_key.value_or(no_color_key), fixed_sampling,
        {fixed_origin[0], fixed_origin[1]}, {fixed_step[0], fixed_step[1]},
        {fractional_step[0], fractional_step[1]},
        {modulation[0], modulation[1], modulation[2], modulation[3]},
        {clip.left, clip.top, clip.right, clip.bottom},
    };
    ID3D11PixelShader* pixel_shader = mask ? alpha_masked_indexed_shader_.Get() : palette ?
        (blend == BlendMode::MultiplyModulated ? multiply_modulated_indexed_shader_.Get() :
            blend == BlendMode::Multiply ? multiply_indexed_shader_.Get() :
            blend == BlendMode::AdditiveModulated ? additive_modulated_indexed_shader_.Get() :
            blend == BlendMode::Additive ? additive_indexed_shader_.Get() :
            blend == BlendMode::Alpha ? alpha_indexed_shader_.Get() :
            color_key ? keyed_indexed_shader_.Get() : indexed_shader_.Get()) :
        blend == BlendMode::Alpha ? alpha_pixel_shader_.Get() :
        blend == BlendMode::MultiplyModulated ? multiply_modulated_pixel_shader_.Get() :
        blend == BlendMode::Multiply ? multiply_pixel_shader_.Get() :
        blend == BlendMode::Multiply2 ? multiply2_pixel_shader_.Get() :
        blend == BlendMode::FillAlpha ? fill_alpha_pixel_shader_.Get() :
        blend == BlendMode::AdditiveModulated ? additive_modulated_pixel_shader_.Get() :
        blend == BlendMode::Additive ? additive_pixel_shader_.Get() :
        color_key ? keyed_pixel_shader_.Get() : pixel_shader_.Get();
    static_assert(sizeof(Geometry) == sizeof(prepared.constants));
    std::memcpy(prepared.constants, &geometry, sizeof(geometry));
    prepared.target = target;
    prepared.target_width = target_width;
    prepared.target_height = target_height;
    prepared.clip = clip;
    prepared.pixel_shader = pixel_shader;
    ID3D11ShaderResourceView* const resources[] = {palette ? nullptr : source, palette ? source : nullptr, palette, background, mask};
    std::memcpy(prepared.resources, resources, sizeof(resources));
    prepared.visible = true;
    return S_OK;
}

bool Compositor::merge_alpha_draw(PreparedDraw& previous, const PreparedDraw& next) const noexcept {
    // The unkeyed BGRA alpha shader uses the unused color key slot for its repeat count.
    constexpr auto offset = offsetof(Geometry, color_key);
    constexpr auto end = offset + sizeof(std::uint32_t);
    if (previous.pixel_shader != alpha_pixel_shader_.Get() || next.pixel_shader != previous.pixel_shader ||
        previous.target != next.target ||
        std::memcmp(previous.resources, next.resources, sizeof(next.resources)) != 0 ||
        std::memcmp(previous.constants, next.constants, offset) != 0 ||
        std::memcmp(previous.constants + end, next.constants + end, sizeof(next.constants) - end) != 0)
        return false;
    std::uint32_t repeats;
    std::memcpy(&repeats, previous.constants + offset, sizeof(repeats));
    if (repeats >= 64) return false;
    ++repeats;
    std::memcpy(previous.constants + offset, &repeats, sizeof(repeats));
    return true;
}

void Compositor::record(ID3D11DeviceContext* context, const PreparedDraw* const* draws, UINT count,
    bool renderer_owned) noexcept {
    if (!context || !count) return;
    constexpr UINT instance_size = sizeof(Geometry);
    if (count > instance_capacity_) {
        UINT capacity = std::max(instance_capacity_, 4096u);
        while (capacity < count) capacity *= 2;
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = capacity * instance_size;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Buffer> buffer;
        if (FAILED(device_->CreateBuffer(&desc, nullptr, &buffer))) return;
        instances_ = buffer;
        instance_capacity_ = capacity;
        instance_next_ = capacity;
        // The new buffer still has to be bound.
        renderer_state_context_ = nullptr;
    }
    // Append to the ring without waiting for the GPU; start over (discarding the old contents) when it is full.
    const bool wrap = instance_next_ + count > instance_capacity_;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(instances_.Get(), 0, wrap ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0,
        &mapped))) return;
    if (wrap) instance_next_ = 0;
    const UINT first = instance_next_;
    auto* const output = static_cast<std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(first) * instance_size;
    for (UINT index = 0; index < count; ++index)
        std::memcpy(output + static_cast<std::size_t>(index) * instance_size, draws[index]->constants, instance_size);
    context->Unmap(instances_.Get(), 0);
    instance_next_ += count;

    // Renderer-owned draws keep these bindings; public compositor calls invalidate the cache.
    const bool bind_renderer_state = !renderer_owned || renderer_state_context_ != context;
    if (bind_renderer_state) {
        context->RSSetState(rasterizer_.Get());
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->IASetInputLayout(input_layout_.Get());
        ID3D11Buffer* const buffer = instances_.Get();
        const UINT stride = instance_size, offset = 0;
        context->IASetVertexBuffers(0, 1, &buffer, &stride, &offset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex_shader_.Get(), nullptr, 0);
        context->GSSetShader(nullptr, nullptr, 0);
        context->HSSetShader(nullptr, nullptr, 0);
        context->DSSetShader(nullptr, nullptr, 0);
        ID3D11SamplerState* samplers[] = {sampler_.Get(), present_sampler_.Get()};
        context->PSSetSamplers(0, 2, samplers);
        renderer_state_context_ = renderer_owned ? context : nullptr;
        renderer_pixel_shader_ = nullptr;
        renderer_target_ = nullptr;
        renderer_viewport_width_ = renderer_viewport_height_ = 0;
    }
    const auto same_run = [](const PreparedDraw& first_draw, const PreparedDraw& next) {
        return next.target == first_draw.target && next.target_width == first_draw.target_width &&
            next.target_height == first_draw.target_height && next.pixel_shader == first_draw.pixel_shader &&
            // A run of draws without clip_in_shader shares one clip as its scissor, so they never discard.
            ((next.clip_in_shader && first_draw.clip_in_shader) ||
                (!next.clip_in_shader && !first_draw.clip_in_shader &&
                    std::memcmp(&next.clip, &first_draw.clip, sizeof(RECT)) == 0)) &&
            std::memcmp(next.resources, first_draw.resources, sizeof(next.resources)) == 0;
    };
    for (UINT start = 0; start < count;) {
        const PreparedDraw& prepared = *draws[start];
        RECT scissor = prepared.clip;
        UINT end = start + 1;
        for (; end < count && same_run(prepared, *draws[end]); ++end) {
            const RECT& clip = draws[end]->clip;
            scissor = {std::min(scissor.left, clip.left), std::min(scissor.top, clip.top),
                std::max(scissor.right, clip.right), std::max(scissor.bottom, clip.bottom)};
        }
        ID3D11RenderTargetView* const target = prepared.target;
        if (renderer_target_ != target) {
            context->OMSetRenderTargets(1, &target, nullptr);
            renderer_target_ = target;
            // Binding a target unbinds any shader resource view of the same texture.
            for (auto& resource : renderer_resources_) resource = reinterpret_cast<ID3D11ShaderResourceView*>(~std::uintptr_t{0});
        }
        if (renderer_viewport_width_ != prepared.target_width || renderer_viewport_height_ != prepared.target_height) {
            const D3D11_VIEWPORT viewport = {0, 0, static_cast<float>(prepared.target_width),
                static_cast<float>(prepared.target_height), 0, 1};
            context->RSSetViewports(1, &viewport);
            renderer_viewport_width_ = prepared.target_width;
            renderer_viewport_height_ = prepared.target_height;
        }
        context->RSSetScissorRects(1, &scissor);
        if (renderer_pixel_shader_ != prepared.pixel_shader) {
            context->PSSetShader(prepared.pixel_shader, nullptr, 0);
            renderer_pixel_shader_ = prepared.pixel_shader;
        }
        if (std::memcmp(prepared.resources, renderer_resources_, sizeof(prepared.resources)) != 0) {
            context->PSSetShaderResources(0, 5, prepared.resources);
            std::memcpy(renderer_resources_, prepared.resources, sizeof(prepared.resources));
        }
        // Draws of one call are rasterized and blended in instance order, as separate calls would be.
        context->DrawInstanced(6, end - start, 0, first + start);
        start = end;
    }
    if (!renderer_owned) {
        ID3D11ShaderResourceView* empty[] = {nullptr, nullptr, nullptr, nullptr, nullptr};
        context->PSSetShaderResources(0, 5, empty);
        invalidate_renderer_bindings();
    }
}

HRESULT Compositor::reserve_water_area(UINT width, UINT height) noexcept {
    if (width <= water_area_.width && height <= water_area_.height) return S_OK;
    WaterArea next;
    next.width = std::max(water_area_.width, (width + 255) & ~255u);
    next.height = std::max(water_area_.height, (height + 255) & ~255u);
    const auto create = [&](DXGI_FORMAT format, bool target, WaterTexture& result) {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = next.width;
        desc.Height = next.height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | (target ? D3D11_BIND_RENDER_TARGET : 0);
        HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &result.texture);
        if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(result.texture.Get(), nullptr, &result.view);
        if (SUCCEEDED(hr) && target) hr = device_->CreateRenderTargetView(result.texture.Get(), nullptr, &result.target);
        return hr;
    };
    HRESULT hr = create(DXGI_FORMAT_R8_UINT, false, next.heights);
    if (SUCCEEDED(hr)) hr = create(DXGI_FORMAT_R32_UINT, true, next.order);
    if (SUCCEEDED(hr)) hr = create(DXGI_FORMAT_R32G32_UINT, true, next.states[0]);
    if (SUCCEEDED(hr)) hr = create(DXGI_FORMAT_R32G32_UINT, true, next.states[1]);
    if (FAILED(hr)) return hr;
    water_area_ = std::move(next);
    return S_OK;
}

HRESULT Compositor::draw_water(ID3D11DeviceContext* context, const WaterDraw& draw) noexcept {
    const LONG area_width = draw.area.right - draw.area.left;
    const LONG area_height = draw.area.bottom - draw.area.top;
    if (!context || !device_ || !draw.target || !draw.source || !draw.tiles ||
        !draw.tile_count || draw.tile_count > (1u << 20) || !draw.heights || !draw.limit_width || !draw.limit_height ||
        !draw.target_width || !draw.target_height || draw.target_width > 0xffff || draw.target_height > 0xffff ||
        draw.area.left < 0 || draw.area.top < 0 || area_width <= 0 || area_height <= 0 ||
        draw.area.right > static_cast<LONG>(draw.target_width) || draw.area.bottom > static_cast<LONG>(draw.target_height) ||
        draw.height_pitch <= static_cast<UINT>(area_width)) return E_INVALIDARG;
    HRESULT result = reserve_water_area(static_cast<UINT>(area_width) + 1, static_cast<UINT>(area_height) + 1);
    if (FAILED(result)) return result;
    if (draw.tile_count > water_tile_capacity_) {
        UINT capacity = std::max(water_tile_capacity_, 1024u);
        while (capacity < draw.tile_count) capacity *= 2;
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = capacity * 16;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SHADER_RESOURCE_VIEW_DESC view_desc = {};
        view_desc.Format = DXGI_FORMAT_R32G32B32A32_SINT;
        view_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        view_desc.Buffer.NumElements = capacity;
        ComPtr<ID3D11Buffer> tiles;
        ComPtr<ID3D11ShaderResourceView> view;
        result = device_->CreateBuffer(&desc, nullptr, &tiles);
        if (FAILED(result)) return result;
        result = device_->CreateShaderResourceView(tiles.Get(), &view_desc, &view);
        if (FAILED(result)) return result;
        water_tiles_ = tiles;
        water_tiles_view_ = view;
        water_tile_capacity_ = capacity;
    }
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    result = context->Map(water_tiles_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(result)) return result;
    auto* const tiles = static_cast<std::int32_t*>(mapped.pData);
    std::uint64_t pixels = 0;
    for (UINT index = 0; index < draw.tile_count; ++index) {
        const RECT& tile = draw.tiles[index];
        tiles[index * 4] = tile.left;
        tiles[index * 4 + 1] = tile.top;
        tiles[index * 4 + 2] = tile.right;
        tiles[index * 4 + 3] = tile.bottom;
        pixels += static_cast<std::uint64_t>(tile.right - tile.left) * static_cast<std::uint64_t>(tile.bottom - tile.top);
    }
    context->Unmap(water_tiles_.Get(), 0);
    const auto set_output = [&](LONG left, LONG top, UINT width, UINT height) {
        D3D11_MAPPED_SUBRESOURCE constants_mapped = {};
        const HRESULT hr = context->Map(water_constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &constants_mapped);
        if (FAILED(hr)) return hr;
        const WaterConstants constants = {
            {draw.area.left, draw.area.top, draw.area.right, draw.area.bottom},
            {static_cast<std::int32_t>(draw.limit_width), static_cast<std::int32_t>(draw.limit_height), 0, 0},
            {left, top, static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)}};
        std::memcpy(constants_mapped.pData, &constants, sizeof(constants));
        context->Unmap(water_constants_.Get(), 0);
        const D3D11_VIEWPORT viewport = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        context->RSSetViewports(1, &viewport);
        const D3D11_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        context->RSSetScissorRects(1, &scissor);
        return S_OK;
    };
    result = set_output(draw.area.left, draw.area.top, water_area_.width, water_area_.height);
    if (FAILED(result)) return result;
    const D3D11_BOX heights_box{0, 0, 0, static_cast<UINT>(area_width) + 1, static_cast<UINT>(area_height) + 1, 1};
    context->UpdateSubresource(water_area_.heights.texture.Get(), 0, &heights_box, draw.heights, draw.height_pitch, 0);
    const float zero[4] = {};
    context->ClearRenderTargetView(water_area_.order.target.Get(), zero);

    ID3D11ShaderResourceView* const empty[5] = {};
    context->PSSetShaderResources(0, 5, empty);
    context->RSSetState(rasterizer_.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(water_vertex_shader_.Get(), nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* const constant_buffer = water_constants_.Get();
    context->VSSetConstantBuffers(0, 1, &constant_buffer);
    context->PSSetConstantBuffers(0, 1, &constant_buffer);
    ID3D11ShaderResourceView* const tile_view = water_tiles_view_.Get();
    context->VSSetShaderResources(0, 1, &tile_view);
    const UINT vertices = draw.tile_count * 6;
    const auto pass = [&](ID3D11PixelShader* pixel_shader, ID3D11RenderTargetView* target, ID3D11ShaderResourceView* order,
        ID3D11ShaderResourceView* state) {
        context->PSSetShaderResources(0, 5, empty);
        context->OMSetRenderTargets(1, &target, nullptr);
        ID3D11ShaderResourceView* const resources[5] = {tile_view, draw.source, water_area_.heights.view.Get(), order, state};
        context->PSSetShaderResources(0, 5, resources);
        context->PSSetShader(pixel_shader, nullptr, 0);
        context->Draw(vertices, 0);
    };
    pass(water_order_shader_.Get(), water_area_.order.target.Get(), nullptr, nullptr);
    pass(water_start_shader_.Get(), water_area_.states[0].target.Get(), water_area_.order.view.Get(), nullptr);
    // A chain of n functions is resolved after ceil(log2(n)) jumps; no chain is longer than the written pixels.
    unsigned current = 0;
    for (std::uint64_t reach = 1; reach < pixels; reach *= 2, current ^= 1)
        pass(water_jump_shader_.Get(), water_area_.states[current ^ 1].target.Get(), nullptr,
            water_area_.states[current].view.Get());
    result = set_output(0, 0, draw.target_width, draw.target_height);
    if (FAILED(result)) {
        context->PSSetShaderResources(0, 5, empty);
        ID3D11ShaderResourceView* const none = nullptr;
        context->VSSetShaderResources(0, 1, &none);
        invalidate_renderer_bindings();
        return result;
    }
    context->OMSetBlendState(water_blend_state_.Get(), nullptr, 0xffffffff);
    pass(water_finish_shader_.Get(), draw.target, nullptr, water_area_.states[current].view.Get());
    ID3D11ShaderResourceView* const none = nullptr;
    context->VSSetShaderResources(0, 1, &none);
    context->PSSetShaderResources(0, 5, empty);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    invalidate_renderer_bindings();
    return S_OK;
}

void Compositor::invalidate_renderer_bindings() noexcept {
    renderer_state_context_ = nullptr;
    renderer_pixel_shader_ = nullptr;
    renderer_target_ = nullptr;
    renderer_viewport_width_ = renderer_viewport_height_ = 0;
    for (auto& resource : renderer_resources_) resource = nullptr;
}

}
