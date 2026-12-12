#include "nis_scaler.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
// The whole source scaled onto a whole output of the given size.
HRESULT upscale(sgl::NisScaler& scaler, ID3D11DeviceContext* context, ID3D11ShaderResourceView* source,
    UINT source_width, UINT source_height, UINT output_width, UINT output_height, ID3D11ShaderResourceView** result) {
    return scaler.upscale_region(context, source, source_width, source_height,
        {0, 0, static_cast<LONG>(source_width), static_cast<LONG>(source_height)}, output_width, output_height,
        {0, 0, static_cast<LONG>(output_width), static_cast<LONG>(output_height)}, result);
}
}

int main() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &context))) return 1;
    sgl::NisScaler scaler;
    if (scaler.initialize(nullptr) != E_INVALIDARG || scaler.initialize(device.Get(), 101) != E_INVALIDARG ||
        FAILED(scaler.initialize(device.Get()))) return 2;
    constexpr UINT width = 36, height = 28;
    std::array<std::uint32_t, width * height> pixels;
    pixels.fill(0xff2050d0);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), width * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> source;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &source))) return 3;
    ID3D11ShaderResourceView* result = nullptr;
    if (upscale(scaler, context.Get(), source.Get(), width, height, 2, 2, &result) != E_INVALIDARG || result)
        return 4;
    if (FAILED(upscale(scaler, context.Get(), source.Get(), width, height, 72, 56, &result)) || !result) return 5;
    ComPtr<ID3D11Resource> resource;
    result->GetResource(&resource);
    ComPtr<ID3D11Texture2D> output;
    if (FAILED(resource.As(&output))) return 6;
    output->GetDesc(&desc);
    if (desc.Width != 72 || desc.Height != 56) return 7;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return 8;
    context->CopyResource(staging.Get(), output.Get());
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return 9;
    for (const auto& point : std::array<std::array<UINT, 2>, 3>{{{0, 0}, {36, 28}, {71, 55}}}) {
        std::uint32_t color = 0;
        std::memcpy(&color, static_cast<const std::uint8_t*>(map.pData) + point[1] * map.RowPitch + point[0] * 4, 4);
        for (unsigned shift = 0; shift < 24; shift += 8) {
            const auto actual = static_cast<int>((color >> shift) & 255);
            const auto expected = static_cast<int>((0xff2050d0u >> shift) & 255);
            if (actual < expected - 2 || actual > expected + 2) { context->Unmap(staging.Get(), 0); return 10; }
        }
    }
    context->Unmap(staging.Get(), 0);
    if (FAILED(upscale(scaler, context.Get(), source.Get(), width, height, 54, 42, &result)) || !result) return 11;
    // Beyond 2x NIS refuses; upscale_region_double doubles a region into the top-left corner of its own texture,
    // which only grows, so a smaller region reuses it.
    if (upscale(scaler, context.Get(), source.Get(), width, height, 84, 66, &result) != E_INVALIDARG) return 17;
    ID3D11ShaderResourceView* doubled = nullptr;
    if (FAILED(scaler.upscale_region_double(context.Get(), source.Get(), width, height, {4, 2, 30, 26}, &doubled)) ||
        !doubled || doubled == result) return 18;
    ID3D11ShaderResourceView* reused = nullptr;
    if (FAILED(scaler.upscale_region_double(context.Get(), source.Get(), width, height, {0, 0, 10, 10}, &reused)) ||
        reused != doubled) return 19;
    if (FAILED(scaler.upscale_region_double(context.Get(), source.Get(), width, height, {4, 2, 30, 26}, &doubled)))
        return 20;
    ComPtr<ID3D11Resource> doubled_resource;
    doubled->GetResource(&doubled_resource);
    ComPtr<ID3D11Texture2D> doubled_texture;
    if (FAILED(doubled_resource.As(&doubled_texture))) return 21;
    D3D11_TEXTURE2D_DESC doubled_desc{};
    doubled_texture->GetDesc(&doubled_desc);
    if (doubled_desc.Width < 52 || doubled_desc.Height < 48) return 22;
    doubled_desc.Usage = D3D11_USAGE_STAGING;
    doubled_desc.BindFlags = 0;
    doubled_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> doubled_staging;
    if (FAILED(device->CreateTexture2D(&doubled_desc, nullptr, &doubled_staging))) return 23;
    context->CopyResource(doubled_staging.Get(), doubled_texture.Get());
    if (FAILED(context->Map(doubled_staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return 24;
    for (const auto& point : std::array<std::array<UINT, 2>, 3>{{{0, 0}, {26, 24}, {51, 47}}}) {
        std::uint32_t color = 0;
        std::memcpy(&color, static_cast<const std::uint8_t*>(map.pData) + point[1] * map.RowPitch + point[0] * 4, 4);
        for (unsigned shift = 0; shift < 24; shift += 8) {
            const auto actual = static_cast<int>((color >> shift) & 255);
            const auto expected = static_cast<int>((0xff2050d0u >> shift) & 255);
            if (actual < expected - 2 || actual > expected + 2) { context->Unmap(doubled_staging.Get(), 0); return 25; }
        }
    }
    context->Unmap(doubled_staging.Get(), 0);
    scaler.reset();

    // A pattern crossing thread-group and output edges must be stable, and sharpness must affect detail.
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            pixels[y * width + x] = x < 8 ? 0xff204060 : x >= width - 8 ? 0xffb08040 :
                ((x / 3 + y / 5) % 2) ? 0xffb08040 : 0xff204060;
        }
    }
    context->UpdateSubresource(texture.Get(), 0, nullptr, pixels.data(), width * 4, 0);
    std::array<std::uint32_t, 72 * 56> low{};
    for (unsigned sharpness : {0u, 100u}) {
        if (FAILED(scaler.initialize(device.Get(), sharpness)) ||
            FAILED(upscale(scaler, context.Get(), source.Get(), width, height, 72, 56, &result))) return 12;
        ComPtr<ID3D11Resource> scaled;
        result->GetResource(&scaled);
        context->CopyResource(staging.Get(), scaled.Get());
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return 13;
        bool different = false;
        for (UINT y = 0; y < 56; ++y) {
            const auto* row = static_cast<const std::uint8_t*>(map.pData) + y * map.RowPitch;
            for (UINT x = 0; x < 72; ++x) {
                std::uint32_t color = 0;
                std::memcpy(&color, row + x * 4, sizeof(color));
                if (sharpness == 0) low[y * 72 + x] = color;
                else if (color != low[y * 72 + x]) different = true;
                if ((color & 0x00ffffff) == 0) { context->Unmap(staging.Get(), 0); return 14; }
                if (x < 4 || x >= 68) {
                    const std::uint32_t expected = x < 4 ? 0xff204060u : 0xffb08040u;
                    for (unsigned shift = 0; shift < 24; shift += 8) {
                        const auto actual = static_cast<int>((color >> shift) & 255);
                        const auto reference = static_cast<int>((expected >> shift) & 255);
                        if (actual < reference - 6 || actual > reference + 6) {
                            context->Unmap(staging.Get(), 0);
                            return 16;
                        }
                    }
                }
            }
        }
        context->Unmap(staging.Get(), 0);
        if (sharpness == 100 && !different) return 15;
        scaler.reset();
    }
    return 0;
}
