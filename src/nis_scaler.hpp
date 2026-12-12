#pragma once

#include <d3d11.h>
#include <wrl/client.h>

namespace sgl {

class NisScaler {
public:
    HRESULT initialize(ID3D11Device* device, unsigned sharpness = 5) noexcept;
    void reset() noexcept;
    // Scales source_region of a source_width x source_height texture into target_region of the scaler's
    // output_width x output_height texture, by 1x to 2x on each axis. Output pixels outside target_region keep
    // their contents, so several regions can be scaled into one output in turn.
    HRESULT upscale_region(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
        UINT source_width, UINT source_height, RECT source_region, UINT output_width, UINT output_height,
        RECT target_region, ID3D11ShaderResourceView** result) noexcept;
    // NIS scales by at most 2x. For a larger enlargement this scales source_region by exactly 2x into a texture of
    // its own, twice the region's size, whose top-left corner holds the result; a smooth filter finishes the rest.
    HRESULT upscale_region_double(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
        UINT source_width, UINT source_height, RECT source_region, ID3D11ShaderResourceView** result) noexcept;

private:
    struct Target {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
        UINT width = 0;
        UINT height = 0;
    };
    // Makes target exactly width x height, or with exact false at least that size (it only grows, so regions of
    // different sizes share it).
    HRESULT ensure_target(Target& target, UINT width, UINT height, bool exact) noexcept;
    HRESULT scale(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source, UINT source_width,
        UINT source_height, RECT source_region, Target& target, RECT target_region) noexcept;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> coefficients_[2];
    Target output_;
    Target doubled_;
    float sharpness_ = 0.05f;
};

}
