/**
 * @file soft_render.cpp
 * @brief Implementação do rasterizador por software; contrato em soft_render.hpp.
 */
#include "soft_render.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace roda::gui {
namespace {

/** @brief Menor de dois valores inteiros dentro de [lo, hi]. @param v Valor. @param lo Mínimo. @param hi Máximo. @return `v` limitado a [lo, hi]. */
int clampi(int v, int lo, int hi) { return std::max(lo, std::min(v, hi)); }

/** @brief Área com sinal do paralelogramo (a, b, c): o dobro da área do triângulo. @param ax @param ay @param bx @param by @param cx @param cy As coordenadas. @return A área com sinal. */
float edge(float ax, float ay, float bx, float by, float cx, float cy) { return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax); }

/** @brief Mistura um pixel de origem (não pré-multiplicado, 0..255 por canal) sobre o destino. @param dst Pixel de destino (RGBA). @param r Vermelho. @param g Verde. @param b Azul. @param a Alfa. */
void blend(uint8_t *dst, float r, float g, float b, float a) {
    const float t = a / 255.0f;
    dst[0] = static_cast<uint8_t>(std::lround(r * t + dst[0] * (1.0f - t)));
    dst[1] = static_cast<uint8_t>(std::lround(g * t + dst[1] * (1.0f - t)));
    dst[2] = static_cast<uint8_t>(std::lround(b * t + dst[2] * (1.0f - t)));
    dst[3] = 255;
}

} // namespace

Image render(const ImDrawData *data, const uint8_t *atlas, int atlas_w, int atlas_h, uint32_t background) {
    Image img;
    img.width = std::max(1, static_cast<int>(data->DisplaySize.x));
    img.height = std::max(1, static_cast<int>(data->DisplaySize.y));
    img.rgba.assign(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4, 0);
    for (std::size_t i = 0; i < img.rgba.size(); i += 4) {
        img.rgba[i + 0] = static_cast<uint8_t>(background >> 24);
        img.rgba[i + 1] = static_cast<uint8_t>(background >> 16);
        img.rgba[i + 2] = static_cast<uint8_t>(background >> 8);
        img.rgba[i + 3] = 255;
    }
    for (int n = 0; n < data->CmdListsCount; ++n) {
        const ImDrawList *list = data->CmdLists[n];
        for (const ImDrawCmd &cmd : list->CmdBuffer) {
            if (cmd.UserCallback != nullptr || cmd.ElemCount < 3)
                continue;
            const int cx0 = clampi(static_cast<int>(cmd.ClipRect.x), 0, img.width), cy0 = clampi(static_cast<int>(cmd.ClipRect.y), 0, img.height);
            const int cx1 = clampi(static_cast<int>(std::ceil(cmd.ClipRect.z)), 0, img.width), cy1 = clampi(static_cast<int>(std::ceil(cmd.ClipRect.w)), 0, img.height);
            for (unsigned k = 0; k + 2 < cmd.ElemCount; k += 3) {
                const ImDrawIdx *idx = list->IdxBuffer.Data + cmd.IdxOffset + k;
                const ImDrawVert &v0 = list->VtxBuffer.Data[cmd.VtxOffset + idx[0]];
                const ImDrawVert &v1 = list->VtxBuffer.Data[cmd.VtxOffset + idx[1]];
                const ImDrawVert &v2 = list->VtxBuffer.Data[cmd.VtxOffset + idx[2]];
                const float area = edge(v0.pos.x, v0.pos.y, v1.pos.x, v1.pos.y, v2.pos.x, v2.pos.y);
                if (std::fabs(area) < 1e-6f)
                    continue;
                const int minx = std::max(cx0, static_cast<int>(std::floor(std::min({v0.pos.x, v1.pos.x, v2.pos.x}))));
                const int maxx = std::min(cx1 - 1, static_cast<int>(std::ceil(std::max({v0.pos.x, v1.pos.x, v2.pos.x}))));
                const int miny = std::max(cy0, static_cast<int>(std::floor(std::min({v0.pos.y, v1.pos.y, v2.pos.y}))));
                const int maxy = std::min(cy1 - 1, static_cast<int>(std::ceil(std::max({v0.pos.y, v1.pos.y, v2.pos.y}))));
                for (int y = miny; y <= maxy; ++y)
                    for (int x = minx; x <= maxx; ++x) {
                        // O ponto de amostra é o centro do pixel **deslocado por um valor minúsculo e fixo**: o ImGui desenha um retângulo como dois triângulos que dividem uma diagonal, e um centro exatamente sobre ela
                        // seria pintado duas vezes (com alfa, ficaria mais opaco que o resto). Com o desvio, nenhum centro cai exatamente numa aresta: cada pixel é de um triângulo só.
                        const float px = static_cast<float>(x) + 0.5001f, py = static_cast<float>(y) + 0.50007f;
                        float w0 = edge(v1.pos.x, v1.pos.y, v2.pos.x, v2.pos.y, px, py) / area;
                        float w1 = edge(v2.pos.x, v2.pos.y, v0.pos.x, v0.pos.y, px, py) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < 0 || w1 < 0 || w2 < 0)
                            continue;
                        const float u = w0 * v0.uv.x + w1 * v1.uv.x + w2 * v2.uv.x;
                        const float v = w0 * v0.uv.y + w1 * v1.uv.y + w2 * v2.uv.y;
                        const int tx = clampi(static_cast<int>(u * static_cast<float>(atlas_w)), 0, atlas_w - 1);
                        const int ty = clampi(static_cast<int>(v * static_cast<float>(atlas_h)), 0, atlas_h - 1);
                        const uint8_t *tex = atlas + (static_cast<std::size_t>(ty) * static_cast<std::size_t>(atlas_w) + static_cast<std::size_t>(tx)) * 4;
                        auto chan = [&](int shift) { return static_cast<float>((v0.col >> shift) & 0xFF) * w0 + static_cast<float>((v1.col >> shift) & 0xFF) * w1 + static_cast<float>((v2.col >> shift) & 0xFF) * w2; };
                        const float r = chan(IM_COL32_R_SHIFT) * tex[0] / 255.0f, g = chan(IM_COL32_G_SHIFT) * tex[1] / 255.0f, b = chan(IM_COL32_B_SHIFT) * tex[2] / 255.0f;
                        const float a = chan(IM_COL32_A_SHIFT) * tex[3] / 255.0f;
                        blend(&img.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) + static_cast<std::size_t>(x)) * 4], r, g, b, a);
                    }
            }
        }
    }
    return img;
}

bool write_ppm(const Image &img, const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr)
        return false;
    std::fprintf(f, "P6\n%d %d\n255\n", img.width, img.height);
    std::vector<uint8_t> rgb(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 3);
    for (std::size_t i = 0, o = 0; i < img.rgba.size(); i += 4, o += 3) {
        rgb[o] = img.rgba[i];
        rgb[o + 1] = img.rgba[i + 1];
        rgb[o + 2] = img.rgba[i + 2];
    }
    const bool ok = std::fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size();
    return std::fclose(f) == 0 && ok;
}

} // namespace roda::gui
