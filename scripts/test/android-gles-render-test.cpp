// SPDX-License-Identifier: GPL-3.0-or-later
#include <SDL3/SDL.h>
#include <GLES3/gl3.h>
#include <d3d8gles.h>
#include <gles_thread.h>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

static IDirect3DDevice8 *device;

static IDirect3DTexture8 *texture(D3DFORMAT format, UINT w, UINT h, UINT mips = 1)
{
    IDirect3DTexture8 *value = nullptr;
    assert(SUCCEEDED(device->CreateTexture(w, h, mips, 0, format, D3DPOOL_MANAGED, &value)));
    return value;
}

static void writeBc1(IDirect3DTexture8 *value, UINT mip, uint16_t color0, uint16_t color1, uint8_t indices)
{
    D3DLOCKED_RECT locked{};
    assert(SUCCEEDED(value->LockRect(mip, &locked, nullptr, 0)));
    const uint8_t block[8] = {uint8_t(color0), uint8_t(color0 >> 8), uint8_t(color1), uint8_t(color1 >> 8), indices, indices, indices, indices};
    const int blocksHigh = mip == 0 ? 2 : 1;
    for (int row = 0; row < blocksHigh; ++row)
        for (int x = 0; x < locked.Pitch; x += sizeof(block))
            std::memcpy(static_cast<uint8_t *>(locked.pBits) + row * locked.Pitch + x, block, sizeof(block));
    assert(SUCCEEDED(value->UnlockRect(mip)));
}

static void draw(IDirect3DTexture8 *value, float left, float top, float right, float bottom, float z, float u, float v, float span = 0.0f)
{
    struct Vertex { float x, y, z, rhw, u, v; };
    const Vertex quad[] = {{left, top, z, 1, u, v}, {right, top, z, 1, u + span, v},
                           {left, bottom, z, 1, u, v + span}, {right, bottom, z, 1, u + span, v + span}};
    device->SetTexture(0, value);
    assert(SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex))));
}

static void drawColored(IDirect3DTexture8 *atlas, float left, float top, uint32_t color, float u, float v)
{
    struct Vertex { float x, y, z, rhw; uint32_t color; float u, v; };
    const Vertex quad[] = {{left, top, 0.5f, 1, color, u, v},
                           {left + 20, top, 0.5f, 1, color, u, v},
                           {left, top + 20, 0.5f, 1, color, u, v},
                           {left + 20, top + 20, 0.5f, 1, color, u, v}};
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    device->SetTexture(0, atlas);
    assert(SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex))));
}

static void pixel(const char *label, int x, int y, std::array<int, 3> wanted)
{
    GLubyte rgba[4]{};
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    assert(glGetError() == GL_NO_ERROR);
    glReadPixels(x, 63 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    std::printf("%s: %u,%u,%u,%u\n", label, rgba[0], rgba[1], rgba[2], rgba[3]);
    for (int i = 0; i < 3; ++i)
        assert(std::abs(wanted[i] - int(rgba[i])) < 3);
}

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "%s\n", SDL_GetError());
        return 2;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    auto *window = SDL_CreateWindow("Vanguard renderer regression", 80, 64, SDL_WINDOW_OPENGL);
    if (!window) {
        std::fprintf(stderr, "%s\n", SDL_GetError());
        return 3;
    }
    auto *d3d = Direct3DCreate8_GLES(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS params{};
    params.BackBufferWidth = 80;
    params.BackBufferHeight = 64;
    params.BackBufferFormat = D3DFMT_A8R8G8B8;
    params.EnableAutoDepthStencil = TRUE;
    params.AutoDepthStencilFormat = D3DFMT_D24S8;
    assert(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, reinterpret_cast<HWND>(window), 0, &params, &device)));
    constexpr GUID unsupported = {0xc212fe63, 0x4ea2, 0x4796, {0xbf, 0x44, 0x33, 0xc3, 0xf3, 0xed, 0xf4, 0xd7}};
    void *iface = device;
    assert(device->QueryInterface(unsupported, &iface) == E_NOINTERFACE && iface == nullptr);
    assert(device->QueryInterface(IID_IDirect3DDevice8, &iface) == S_OK && iface == device);
    static_cast<IDirect3DDevice8 *>(iface)->Release();
    assert(d3d8gles_SetVirtualBackbuffer(80, 64, 80, 64, 0));
    auto *blue = texture(D3DFMT_DXT1, 8, 8);
    auto *green = texture(D3DFMT_DXT1, 8, 8);
    writeBc1(blue, 0, 0x001f, 0, 0);
    writeBc1(green, 0, 0x07e0, 0, 0);
    auto *mips = texture(D3DFMT_DXT1, 8, 8, 2);
    writeBc1(mips, 0, 0xffff, 0, 0);
    writeBc1(mips, 1, 0, 0xffff, 0xff);
    auto *atlas = texture(D3DFMT_A8R8G8B8, 2, 2);
    D3DLOCKED_RECT locked{};
    assert(SUCCEEDED(atlas->LockRect(0, &locked, nullptr, 0)));
    const uint32_t texels[4] = {0x80ff0000, 0x00ff0000, 0xff00ff00, 0xffff00ff};
    for (int y = 0; y < 2; ++y)
        std::memcpy(static_cast<uint8_t *>(locked.pBits) + y * locked.Pitch, texels + y * 2, 8);
    assert(SUCCEEDED(atlas->UnlockRect(0)));
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
    device->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    // Leave close depth in the old scene, then switch away to a smaller pass
    // before returning to the backbuffer for the next frame's clear.
    IDirect3DSurface8 *backbuffer = nullptr;
    IDirect3DSurface8 *depth = nullptr;
    IDirect3DSurface8 *smallDepth = nullptr;
    IDirect3DTexture8 *smallTarget = nullptr;
    IDirect3DSurface8 *smallSurface = nullptr;
    assert(SUCCEEDED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)));
    assert(SUCCEEDED(device->GetDepthStencilSurface(&depth)));
    assert(SUCCEEDED(device->CreateTexture(80, 32, 1, D3DUSAGE_RENDERTARGET,
        D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &smallTarget)));
    assert(SUCCEEDED(smallTarget->GetSurfaceLevel(0, &smallSurface)));
    assert(SUCCEEDED(device->CreateDepthStencilSurface(80, 32, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, &smallDepth)));
    device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 0, 0);
    assert(SUCCEEDED(device->SetRenderTarget(smallSurface, smallDepth)));
    const D3DVIEWPORT8 smallViewport = {0, 0, 80, 32, 0, 1};
    assert(SUCCEEDED(device->SetViewport(&smallViewport)));
    assert(SUCCEEDED(device->SetRenderTarget(backbuffer, depth)));
    device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xff000000, 1, 0);
    const D3DVIEWPORT8 worldViewport = {0, 0, 80, 64, 0, 1};
    assert(SUCCEEDED(device->SetViewport(&worldViewport)));
    device->BeginScene();
    draw(blue, 0, 0, 80, 64, 0.25f, 0.25f, 0.25f);
    draw(green, 0, 0, 80, 64, 0.75f, 0.25f, 0.25f);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    draw(atlas, 8, 8, 32, 24, 0.5f, 0.25f, 0.25f);
    draw(atlas, 8, 32, 32, 56, 0.5f, 0.75f, 0.25f);
    device->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_POINT);
    draw(mips, 48, 8, 50, 10, 0.5f, 0.0f, 0.0f, 1.0f);
    // Sample an opaque atlas cell using explicit zero vertex alpha.
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    drawColored(atlas, 52, 36, 0x00ffffff, 0.25f, 0.75f);
    device->EndScene();
    pixel("Lower scene survives smaller render target pass", 76, 52, {0, 0, 255});
    pixel("Near textured geometry occludes far geometry", 64, 24, {0, 0, 255});
    pixel("Semi-transparent UI atlas tile", 20, 16, {128, 0, 127});
    pixel("Transparent UI atlas tile", 20, 40, {0, 0, 255});
    pixel("Transparent lower BC1 mip with an opaque top mip", 48, 8, {0, 0, 255});
    pixel("Diffuse alpha zero leaves opaque atlas cell invisible", 60, 44, {0, 0, 255});

    // Both texture sampling and CopyRects must address an offscreen surface
    // from its top, including when its geometry is subject to face culling.
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    device->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    assert(SUCCEEDED(device->SetRenderTarget(smallSurface, smallDepth)));
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1, 0);
    const D3DVIEWPORT8 lowerHalf = {0, 16, 80, 16, 0, 1};
    assert(SUCCEEDED(device->SetViewport(&lowerHalf)));
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff00ff00, 1, 0);
    assert(SUCCEEDED(device->SetViewport(&smallViewport)));
    device->BeginScene();
    draw(blue, 0, 0, 80, 16, 0.5f, 0.25f, 0.25f);
    device->EndScene();
    assert(SUCCEEDED(device->SetRenderTarget(backbuffer, depth)));
    device->BeginScene();
    draw(smallTarget, 8, 8, 40, 56, 0.5f, 0.0f, 0.0f, 1.0f);
    device->EndScene();
    pixel("Render target texture samples the top row at v=0", 20, 12, {0, 0, 255});
    pixel("Render target texture samples the bottom row at v=1", 20, 52, {0, 255, 0});
    IDirect3DSurface8 *copy = nullptr;
    assert(SUCCEEDED(device->CreateImageSurface(80, 32, D3DFMT_A8R8G8B8, &copy)));
    assert(SUCCEEDED(device->CopyRects(smallSurface, nullptr, 0, copy, nullptr)));
    assert(SUCCEEDED(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY)));
    uint32_t firstPixel, lastRow;
    const auto *pixels = static_cast<const uint8_t *>(locked.pBits);
    std::memcpy(&firstPixel, pixels, sizeof(firstPixel));
    std::memcpy(&lastRow, pixels + locked.Pitch * 31, sizeof(lastRow));
    std::printf("CopyRects top and bottom: %08x,%08x\n", firstPixel, lastRow);
    assert(firstPixel == 0xff0000ff && lastRow == 0xff00ff00);
    assert(SUCCEEDED(copy->UnlockRect()));
    copy->Release();

    // Disabled cameos shade the same atlas with the ordinary 2D alpha draw.
    // Use deliberately colored RGB under zero alpha to catch exposed texels.
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff0000ff, 1, 0);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->BeginScene();
    drawColored(atlas, 4, 4, 0xff606060, 0.75f, 0.25f);
    drawColored(atlas, 28, 4, 0xff606060, 0.25f, 0.25f);
    drawColored(atlas, 4, 28, 0xff606060, 0.25f, 0.75f);
    drawColored(atlas, 28, 28, 0xffffffff, 0.25f, 0.75f);
    drawColored(atlas, 52, 28, 0xffffffff, 0.25f, 0.75f);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    drawColored(nullptr, 52, 28, 0x80000000, 0.0f, 0.0f);
    device->EndScene();
    pixel("Disabled cameo masks zero-alpha atlas texels", 14, 14, {0, 0, 255});
    pixel("Disabled cameo retains partial atlas alpha", 38, 14, {48, 0, 127});
    pixel("Restricted cameo is dimmed", 14, 38, {0, 96, 0});
    pixel("Available cameo retains the atlas color", 38, 38, {0, 255, 0});
    pixel("Cooldown overlay darkens the available art", 62, 38, {0, 127, 0});

    // Text and fog use single-level textures. At the boundary, linear sampling
    // must blend coverage, while the point-sampled comparison stays clear.
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff0000ff, 1, 0);
    device->BeginScene();
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    drawColored(atlas, 4, 4, 0xffffffff, 0.51f, 0.25f);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    drawColored(atlas, 28, 4, 0xffffffff, 0.51f, 0.25f);
    device->EndScene();
    pixel("Point-sampled atlas coverage at an edge", 14, 14, {0, 0, 255});
    pixel("Linear atlas coverage at the same edge", 38, 14, {61, 0, 194});
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);

    // Update a single 4x4 atlas cell without altering the neighbouring icons.
    IDirect3DSurface8 *sourceCell = nullptr;
    IDirect3DSurface8 *destinationAtlas = nullptr;
    assert(SUCCEEDED(mips->GetSurfaceLevel(1, &sourceCell)));
    assert(SUCCEEDED(green->GetSurfaceLevel(0, &destinationAtlas)));
    const RECT cell = {0, 0, 4, 4};
    const POINT lowerRight = {4, 4};
    const POINT outside = {8, 4};
    assert(device->CopyRects(sourceCell, &cell, 1, destinationAtlas, &outside) == D3DERR_INVALIDCALL);
    assert(SUCCEEDED(device->CopyRects(sourceCell, &cell, 1, destinationAtlas, &lowerRight)));
    sourceCell->Release();
    destinationAtlas->Release();
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff0000ff, 1, 0);
    device->BeginScene();
    draw(green, 4, 4, 24, 24, 0.5f, 0.25f, 0.25f);
    draw(green, 28, 4, 48, 24, 0.5f, 0.75f, 0.75f);
    device->EndScene();
    pixel("Compressed atlas update preserves the neighbouring icon", 14, 14, {0, 255, 0});
    pixel("Compressed atlas update copies alpha into the selected cell", 38, 14, {0, 0, 255});

    // The pixel shader reads a secondary vertex color only when the vertex
    // layout supplies it. First cache the otherwise identical unlit shader.
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_SPECULAR);
    device->BeginScene();
    drawColored(nullptr, 4, 28, 0xffffffff, 0, 0);
    struct SpecularVertex { float x, y, z, rhw; uint32_t diffuse, specular; float u, v; };
    const SpecularVertex specularQuad[] = {
        {28, 28, 0.5f, 1, 0, 0xffff0000, 0, 0}, {48, 28, 0.5f, 1, 0, 0xffff0000, 0, 0},
        {28, 48, 0.5f, 1, 0, 0xffff0000, 0, 0}, {48, 48, 0.5f, 1, 0, 0xffff0000, 0, 0},
    };
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1);
    assert(SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, specularQuad, sizeof(SpecularVertex))));
    device->EndScene();
    pixel("Shader without secondary vertex color", 14, 38, {0, 0, 0});
    pixel("Shader with secondary vertex color", 38, 38, {255, 0, 0});
    device->SetTexture(0, nullptr);

    // The soft shoreline blends by the destination alpha initialized by the scene.
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVDESTALPHA);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0x400000ff, 1, 0);
    device->BeginScene();
    draw(atlas, 4, 4, 24, 24, 0.5f, 0.25f, 0.25f);
    device->EndScene();
    pixel("Shoreline blend reads the preserved scene alpha", 14, 14, {64, 0, 191});

    // Heat distortion samples a full-size copy of the scene as a texture.
    IDirect3DTexture8 *heatBackground = nullptr;
    assert(SUCCEEDED(device->CreateTexture(80, 64, 1, D3DUSAGE_RENDERTARGET,
        params.BackBufferFormat, D3DPOOL_DEFAULT, &heatBackground)));
    IDirect3DSurface8 *heatSurface = nullptr;
    assert(SUCCEEDED(heatBackground->GetSurfaceLevel(0, &heatSurface)));
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff00ff00, 1, 0);
    device->BeginScene();
    draw(blue, 0, 0, 80, 32, 0.5f, 0.25f, 0.25f);
    device->EndScene();
    assert(SUCCEEDED(device->CopyRects(backbuffer, nullptr, 0, heatSurface, nullptr)));
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xffff0000, 1, 0);
    device->BeginScene();
    draw(heatBackground, 0, 0, 80, 64, 0.5f, 0, 0, 1);
    device->EndScene();
    pixel("Heat distortion copies the top of the scene", 20, 12, {0, 0, 255});
    pixel("Heat distortion copies the bottom of the scene", 20, 52, {0, 255, 0});

    // Render2D sends XYZ clip-space vertices. Two adjacent two-pixel tiles
    // should stay blue even though the next texel in the atlas is red.
    auto *buttonAtlas = texture(D3DFMT_A8R8G8B8, 4, 1);
    assert(SUCCEEDED(buttonAtlas->LockRect(0, &locked, nullptr, 0)));
    const uint32_t buttonTexels[] = {0xffff0000, 0xff0000ff, 0xff0000ff, 0xffff0000};
    std::memcpy(locked.pBits, buttonTexels, sizeof(buttonTexels));
    assert(SUCCEEDED(buttonAtlas->UnlockRect(0)));
    device->SetVertexShader(D3DFVF_XYZ | D3DFVF_TEX1);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    device->SetTexture(0, buttonAtlas);
    device->BeginScene();
    const auto drawButtonTile = [](float x, float y, float offset) {
        struct Vertex { float x, y, z, u, v; };
        const float left = (x + offset) * (2.0f / 80.0f) - 1.0f;
        const float right = left + 4.0f / 80.0f;
        const float top = 1.0f - (y + offset) * (2.0f / 64.0f);
        const float bottom = top - 8.0f / 64.0f;
        const Vertex tile[] = {{left, top, 0.5f, 0.25f, 0.0f}, {right, top, 0.5f, 0.75f, 0.0f},
                               {left, bottom, 0.5f, 0.25f, 1.0f}, {right, bottom, 0.5f, 0.75f, 1.0f}};
        assert(SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tile, sizeof(Vertex))));
    };
    drawButtonTile(8, 8, -0.5f);
    drawButtonTile(10, 8, -0.5f);
    drawButtonTile(8, 16, 0.0f);
    drawButtonTile(10, 16, 0.0f);
    device->EndScene();
    pixel("D3D half-pixel bias leaks the adjacent atlas color in GLES", 9, 9, {128, 0, 128});
    pixel("GLES button tile stays blue on the left of the seam", 9, 17, {0, 0, 255});
    pixel("GLES button tile stays blue on the right of the seam", 10, 17, {0, 0, 255});
    device->SetTexture(0, nullptr);
    buttonAtlas->Release();
    heatSurface->Release();
    heatBackground->Release();
    smallDepth->Release();
    smallSurface->Release();
    smallTarget->Release();
    depth->Release();
    backbuffer->Release();
    mips->Release();
    atlas->Release();
    green->Release();
    blue->Release();
    device->Release();
    d3d->Release();
    gxrt::stop();
    SDL_DestroyWindow(window);
    SDL_Quit();
}
