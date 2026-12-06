#include "nis_scaler.hpp"
#include "diagnostics.hpp"

#include <d3dcompiler.h>
#define NIS_ALIGNED(x)
#include "NIS_Config.h"
#include "nis_shader.hpp"

using Microsoft::WRL::ComPtr;

namespace sgl {

HRESULT NisScaler::initialize(ID3D11Device* device, unsigned sharpness) noexcept {
    if (!device || device_ || sharpness > 100) return E_INVALIDARG;
    const D3D_SHADER_MACRO defines[] = {
        {"NIS_BLOCK_WIDTH", "32"}, {"NIS_BLOCK_HEIGHT", "24"},
        {"NIS_THREAD_GROUP_SIZE", "256"}, {"NIS_VIEWPORT_SUPPORT", "1"}, {nullptr, nullptr}
    };
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> diagnostics;
    HRESULT hr = D3DCompile(nis_shader, sizeof(nis_shader) - 1, nullptr, defines, nullptr,
        "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &diagnostics);
    if (FAILED(hr)) {
        // DIAG(fallback)
        log_line("NIS shader compilation failed: %s",
            diagnostics ? static_cast<const char*>(diagnostics->GetBufferPointer()) : "(no compiler output)");
        return hr;
    }
    ComPtr<ID3D11ComputeShader> shader;
    hr = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
    if (FAILED(hr)) return hr;

    ComPtr<ID3D11ShaderResourceView> coefficients[2];
    const void* values[] = {coef_scale, coef_usm};
    for (unsigned index = 0; index < 2; ++index) {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = 2;
        desc.Height = 64;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data{values[index], 32, 0};
        ComPtr<ID3D11Texture2D> texture;
        hr = device->CreateTexture2D(&desc, &data, &texture);
        if (FAILED(hr)) return hr;
        hr = device->CreateShaderResourceView(texture.Get(), nullptr, &coefficients[index]);
        if (FAILED(hr)) return hr;
    }

    D3D11_BUFFER_DESC buffer_desc = {};
    buffer_desc.ByteWidth = sizeof(NISConfig);
    buffer_desc.Usage = D3D11_USAGE_DEFAULT;
    buffer_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&buffer_desc, nullptr, &constants);
    if (FAILED(hr)) return hr;
    D3D11_SAMPLER_DESC sampler_desc = {};
    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    hr = device->CreateSamplerState(&sampler_desc, &sampler);
    if (FAILED(hr)) return hr;
    sharpness_ = static_cast<float>(sharpness) / 100.0f;
    device_ = device;
    shader_ = shader;
    constants_ = constants;
    sampler_ = sampler;
    coefficients_[0] = coefficients[0];
    coefficients_[1] = coefficients[1];
    return S_OK;
}

void NisScaler::reset() noexcept {
    output_uav_.Reset();
    output_view_.Reset();
    output_.Reset();
    coefficients_[0].Reset();
    coefficients_[1].Reset();
    sampler_.Reset();
    constants_.Reset();
    shader_.Reset();
    device_.Reset();
    output_width_ = output_height_ = 0;
}

HRESULT NisScaler::upscale(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
    UINT source_width, UINT source_height, UINT output_width, UINT output_height,
    ID3D11ShaderResourceView** result) noexcept {
    return upscale_region(context, source, source_width, source_height,
        {0, 0, static_cast<LONG>(source_width), static_cast<LONG>(source_height)}, output_width, output_height,
        {0, 0, static_cast<LONG>(output_width), static_cast<LONG>(output_height)}, result);
}

HRESULT NisScaler::upscale_region(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
    UINT source_width, UINT source_height, RECT source_region, UINT output_width, UINT output_height,
    RECT target_region, ID3D11ShaderResourceView** result) noexcept {
    if (!device_ || !context || !source || !result) return E_INVALIDARG;
    const auto inside = [](const RECT& rect, UINT width, UINT height) {
        return rect.left >= 0 && rect.top >= 0 && rect.left < rect.right && rect.top < rect.bottom &&
            static_cast<UINT>(rect.right) <= width && static_cast<UINT>(rect.bottom) <= height;
    };
    if (!inside(source_region, source_width, source_height) || !inside(target_region, output_width, output_height))
        return E_INVALIDARG;
    const auto target_width = static_cast<UINT>(target_region.right - target_region.left);
    const auto target_height = static_cast<UINT>(target_region.bottom - target_region.top);
    NISConfig config{};
    if (!NVScalerUpdateConfig(config, sharpness_, static_cast<UINT>(source_region.left),
        static_cast<UINT>(source_region.top), static_cast<UINT>(source_region.right - source_region.left),
        static_cast<UINT>(source_region.bottom - source_region.top), source_width, source_height,
        static_cast<UINT>(target_region.left), static_cast<UINT>(target_region.top), target_width, target_height,
        output_width, output_height)) return E_INVALIDARG;
    if (!output_ || output_width != output_width_ || output_height != output_height_) {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = output_width;
        desc.Height = output_height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        ComPtr<ID3D11UnorderedAccessView> uav;
        HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &texture);
        if (FAILED(hr)) return hr;
        hr = device_->CreateShaderResourceView(texture.Get(), nullptr, &view);
        if (FAILED(hr)) return hr;
        hr = device_->CreateUnorderedAccessView(texture.Get(), nullptr, &uav);
        if (FAILED(hr)) return hr;
        output_ = texture;
        output_view_ = view;
        output_uav_ = uav;
        output_width_ = output_width;
        output_height_ = output_height;
    }
    context->UpdateSubresource(constants_.Get(), 0, nullptr, &config, 0, 0);
    ID3D11ShaderResourceView* inputs[] = {source, coefficients_[0].Get(), coefficients_[1].Get()};
    ID3D11UnorderedAccessView* output = output_uav_.Get();
    ID3D11Buffer* constants = constants_.Get();
    ID3D11SamplerState* sampler = sampler_.Get();
    context->CSSetShaderResources(0, 3, inputs);
    context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
    context->CSSetConstantBuffers(0, 1, &constants);
    context->CSSetSamplers(0, 1, &sampler);
    context->CSSetShader(shader_.Get(), nullptr, 0);
    context->Dispatch((target_width + 31) / 32, (target_height + 23) / 24, 1);
    ID3D11ShaderResourceView* empty_inputs[] = {nullptr, nullptr, nullptr};
    ID3D11UnorderedAccessView* empty_output = nullptr;
    context->CSSetUnorderedAccessViews(0, 1, &empty_output, nullptr);
    context->CSSetShaderResources(0, 3, empty_inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* empty_constants = nullptr;
    ID3D11SamplerState* empty_sampler = nullptr;
    context->CSSetConstantBuffers(0, 1, &empty_constants);
    context->CSSetSamplers(0, 1, &empty_sampler);
    *result = output_view_.Get();
    return S_OK;
}

}
