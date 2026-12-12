#include "nis_scaler.hpp"

#include <algorithm>

#define NIS_ALIGNED(x)
#include "NIS_Config.h"
#include "shaders/nis_shaders.hpp"

using Microsoft::WRL::ComPtr;

namespace sgl {

namespace {
// The scaler's settings for source_region into target_region of a target_width x target_height texture; false when
// NIS cannot scale it (outside the textures, or not 1x to 2x on each axis).
bool configure(NISConfig& config, float sharpness, UINT source_width, UINT source_height, RECT source_region,
    UINT target_width, UINT target_height, RECT target_region) noexcept {
    const auto inside = [](const RECT& rect, UINT width, UINT height) {
        return rect.left >= 0 && rect.top >= 0 && rect.left < rect.right && rect.top < rect.bottom &&
            static_cast<UINT>(rect.right) <= width && static_cast<UINT>(rect.bottom) <= height;
    };
    return inside(source_region, source_width, source_height) && inside(target_region, target_width, target_height) &&
        NVScalerUpdateConfig(config, sharpness, static_cast<UINT>(source_region.left),
            static_cast<UINT>(source_region.top), static_cast<UINT>(source_region.right - source_region.left),
            static_cast<UINT>(source_region.bottom - source_region.top), source_width, source_height,
            static_cast<UINT>(target_region.left), static_cast<UINT>(target_region.top),
            static_cast<UINT>(target_region.right - target_region.left),
            static_cast<UINT>(target_region.bottom - target_region.top), target_width, target_height);
}
}

HRESULT NisScaler::initialize(ID3D11Device* device, unsigned sharpness) noexcept {
    if (!device || device_ || sharpness > 100) return E_INVALIDARG;
    // The scaler is a compute shader of shader model 5.0. Devices below feature level 11_0 (WARP under older runtimes,
    // some translation layers) present with PresentSharp instead.
    if (device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return DXGI_ERROR_UNSUPPORTED;
    ComPtr<ID3D11ComputeShader> shader;
    HRESULT hr = device->CreateComputeShader(nis_main, sizeof(nis_main), nullptr, &shader);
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
    output_ = {};
    doubled_ = {};
    coefficients_[0].Reset();
    coefficients_[1].Reset();
    sampler_.Reset();
    constants_.Reset();
    shader_.Reset();
    device_.Reset();
}

HRESULT NisScaler::upscale_region(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
    UINT source_width, UINT source_height, RECT source_region, UINT output_width, UINT output_height,
    RECT target_region, ID3D11ShaderResourceView** result) noexcept {
    NISConfig config{};
    if (!device_ || !context || !source || !result || !configure(config, sharpness_, source_width, source_height,
        source_region, output_width, output_height, target_region)) return E_INVALIDARG;
    const HRESULT hr = ensure_target(output_, output_width, output_height, true);
    if (FAILED(hr)) return hr;
    const HRESULT scaled = scale(context, source, source_width, source_height, source_region, output_, target_region);
    if (FAILED(scaled)) return scaled;
    *result = output_.view.Get();
    return S_OK;
}

HRESULT NisScaler::upscale_region_double(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
    UINT source_width, UINT source_height, RECT source_region, ID3D11ShaderResourceView** result) noexcept {
    if (!device_ || !context || !source || !result || source_region.right <= source_region.left ||
        source_region.bottom <= source_region.top) return E_INVALIDARG;
    const auto width = static_cast<UINT>(source_region.right - source_region.left) * 2;
    const auto height = static_cast<UINT>(source_region.bottom - source_region.top) * 2;
    const HRESULT hr = ensure_target(doubled_, width, height, false);
    if (FAILED(hr)) return hr;
    const HRESULT scaled = scale(context, source, source_width, source_height, source_region, doubled_,
        {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)});
    if (FAILED(scaled)) return scaled;
    *result = doubled_.view.Get();
    return S_OK;
}

HRESULT NisScaler::ensure_target(Target& target, UINT width, UINT height, bool exact) noexcept {
    if (target.texture && (exact ? target.width == width && target.height == height :
        target.width >= width && target.height >= height)) return S_OK;
    if (!exact) {
        width = (std::max)(width, target.width);
        height = (std::max)(height, target.height);
    }
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    Target next;
    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &next.texture);
    if (FAILED(hr)) return hr;
    hr = device_->CreateShaderResourceView(next.texture.Get(), nullptr, &next.view);
    if (FAILED(hr)) return hr;
    hr = device_->CreateUnorderedAccessView(next.texture.Get(), nullptr, &next.uav);
    if (FAILED(hr)) return hr;
    next.width = width;
    next.height = height;
    target = next;
    return S_OK;
}

HRESULT NisScaler::scale(ID3D11DeviceContext* context, ID3D11ShaderResourceView* source, UINT source_width,
    UINT source_height, RECT source_region, Target& target, RECT target_region) noexcept {
    NISConfig config{};
    if (!configure(config, sharpness_, source_width, source_height, source_region, target.width, target.height,
        target_region)) return E_INVALIDARG;
    const auto target_width = static_cast<UINT>(target_region.right - target_region.left);
    const auto target_height = static_cast<UINT>(target_region.bottom - target_region.top);
    context->UpdateSubresource(constants_.Get(), 0, nullptr, &config, 0, 0);
    ID3D11ShaderResourceView* inputs[] = {source, coefficients_[0].Get(), coefficients_[1].Get()};
    ID3D11UnorderedAccessView* output = target.uav.Get();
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
    return S_OK;
}

}
