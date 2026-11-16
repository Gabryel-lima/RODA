/**
 * @file gui_views.hpp
 * @brief As telas da interface gráfica (D-037, D-052), desenhadas com Dear ImGui sobre o estado de ::roda::gui::Model.
 */
#pragma once

#include "gui_model.hpp"

namespace roda::gui {

/** @brief Um retângulo na janela, em pixels (canto superior esquerdo e inferior direito). */
struct Rect {
    float x0 = 0, y0 = 0; /**< Canto superior esquerdo. */
    float x1 = 0, y1 = 0; /**< Canto inferior direito. */
    /** @brief Centro horizontal. @return A coordenada x do centro. */
    float cx() const noexcept { return (x0 + x1) / 2; }
    /** @brief Centro vertical. @return A coordenada y do centro. */
    float cy() const noexcept { return (y0 + y1) / 2; }
};

/** @brief Onde ficaram os botões no último quadro desenhado (para o teste clicar neles; vazio, com tudo em zero, antes do primeiro quadro). */
struct ButtonRects {
    Rect connect;   /**< "Connect". */
    Rect test_all;  /**< "Test all". */
    Rect refresh;   /**< "Refresh". */
    Rect first_test; /**< O "Test" da primeira linha da tabela (zero se a tabela está vazia). */
};

/** @brief Os botões do último quadro de ::roda::gui::draw_frame desta thread. @return Os retângulos. */
const ButtonRects &button_rects() noexcept;

/**
 * @brief Desenha um quadro: as telas de conexão, de dispositivos (com o teste) e do cabo, mais a linha de mensagem.
 * @details Tem de ser chamada entre `ImGui::NewFrame()` e `ImGui::Render()`. Os botões chamam as ações do modelo **durante** o quadro (bloqueiam até terminar).
 * @param m O estado e as ações. @param width Largura da janela em pixels (as telas se dividem por ela). @param height Altura em pixels.
 */
void draw_frame(Model &m, float width, float height);

} // namespace roda::gui
