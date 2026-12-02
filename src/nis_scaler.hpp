#pragma once

#include <d3d11.h>
#include <wrl/client.h>

namespace sgl {

class NisScaler {
public:
    HRESULT initialize(ID3D11Device* device, unsigned sharpness = 5) noexcept;
    void reset() noexcept;
    HRESULT upscale(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
        UINT source_width, UINT source_height, UINT output_width, UINT output_height,
        ID3D11ShaderResourceView** result) noexcept;
    // Scales source_region of a source_width x source_height texture into target_region of the scaler's
    // output_width x output_height texture, by 1x to 2x on each axis. Output pixels outside target_region keep
    // their contents, so several regions can be scaled into one output in turn.
    HRESULT upscale_region(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
        UINT source_width, UINT source_height, RECT source_region, UINT output_width, UINT output_height,
        RECT target_region, ID3D11ShaderResourceView** result) noexcept;

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> coefficients_[2];
    Microsoft::WRL::ComPtr<ID3D11Texture2D> output_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> output_view_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> output_uav_;
    float sharpness_ = 0.05f;
    UINT output_width_ = 0;
    UINT output_height_ = 0;
};

}
