/**
 * @file soft_render.hpp
 * @brief Rasterizador por software das listas de desenho do Dear ImGui (D-052): transforma um quadro em pixels, **sem janela, sem GPU e sem OpenGL**.
 * @details Serve a duas coisas: o teste da interface sem janela (o quadro tem de ter pixels de verdade) e uma "captura de tela" em PPM que se abre em qualquer visualizador. Faz o que o ImGui pede para desenhar
 * interface: triângulos com cor por vértice, textura do atlas da fonte (amostragem pelo ponto mais próximo), recorte retangular e mistura por alfa. Não usa índices de 32 bits além do que o ImGui gera, nem shaders.
 */
#pragma once

#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace roda::gui {

/** @brief Uma imagem RGBA de 8 bits por canal, em ordem de linhas, de cima para baixo. */
struct Image {
    int width = 0;                 /**< Largura em pixels. */
    int height = 0;                /**< Altura em pixels. */
    std::vector<uint8_t> rgba;     /**< `width*height*4` bytes. */
};

/**
 * @brief Desenha as listas de um quadro numa imagem.
 * @param data O resultado de `ImGui::GetDrawData()` depois de `ImGui::Render()`. @param atlas Os pixels RGBA32 do atlas da fonte (de `ImFontAtlas::GetTexDataAsRGBA32`). @param atlas_w Largura do atlas. @param atlas_h Altura do atlas.
 * @param background Cor de fundo (RGBA). @return A imagem do tamanho de `data->DisplaySize`.
 */
Image render(const ImDrawData *data, const uint8_t *atlas, int atlas_w, int atlas_h, uint32_t background);

/**
 * @brief Grava uma imagem no formato PPM (P6, sem canal alfa).
 * @param img A imagem. @param path O arquivo (sobrescreve). @return true se gravou.
 */
bool write_ppm(const Image &img, const std::string &path);

} // namespace roda::gui
