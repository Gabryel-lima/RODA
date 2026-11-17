/**
 * @file gui_views.cpp
 * @brief Implementação das telas; contrato em gui_views.hpp.
 */
#include "gui_views.hpp"

#include "imgui.h"

namespace roda::gui {
namespace {

/** @brief Cor do texto de um teste aprovado (verde). */
constexpr ImVec4 kPassColor{0.30f, 0.85f, 0.35f, 1.0f};
/** @brief Cor do texto de um teste que falhou ou de um erro (vermelho). */
constexpr ImVec4 kFailColor{0.95f, 0.30f, 0.30f, 1.0f};
/** @brief Cor do texto de um dispositivo por software (amarelo: não prova nada sobre uma GPU). */
constexpr ImVec4 kSoftColor{0.90f, 0.80f, 0.30f, 1.0f};

/** @brief Os botões do último quadro (por thread: o ImGui tem um contexto por thread de uso). */
thread_local ButtonRects g_rects;

/** @brief O retângulo do último item desenhado. @return O retângulo. */
Rect last_item_rect() {
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    return Rect{a.x, a.y, b.x, b.y};
}

/** @brief Um item de lista que quebra a linha em vez de cortar o texto. @param text O texto. */
void bullet(const char *text) {
    ImGui::Bullet();
    ImGui::TextWrapped("%s", text);
}

/** @brief Tela de conexão: host, porta, arquivo da chave e o botão. @param m Estado. */
void connection_screen(Model &m) {
    ImGui::TextWrapped("Share another machine's devices (it runs 'roda serve'):");
    ImGui::InputText("host", m.form.host, sizeof m.form.host);
    ImGui::InputInt("port", &m.form.port);
    ImGui::InputText("key file", m.form.key_path, sizeof m.form.key_path);
    const bool connect = ImGui::Button("Connect");
    g_rects.connect = last_item_rect();
    if (connect)
        (void)m.connect();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Data travels in the clear: use a direct cable or a network you trust.");
    ImGui::PopStyleColor();
}

/** @brief Tela de dispositivos: a tabela e os botões de teste. @param m Estado. */
void devices_screen(Model &m) {
    const bool test_all = ImGui::Button("Test all");
    g_rects.test_all = last_item_rect();
    ImGui::SameLine();
    const bool refresh = ImGui::Button("Refresh");
    g_rects.refresh = last_item_rect();
    g_rects.first_test = Rect{};
    if (test_all)
        m.run_all_tests();
    if (refresh)
        m.refresh();
    if (ImGui::BeginTable("devices", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("id", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("memory", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("test", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("result", ImGuiTableColumnFlags_WidthStretch, 3.5f);
        ImGui::TableHeadersRow();
        const std::vector<DeviceRow> &rows = m.rows();
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const DeviceRow &r = rows[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(r.id.c_str());
            ImGui::TableNextColumn();
            if (r.software)
                ImGui::TextColored(kSoftColor, "%s (software)", r.name.c_str());
            else
                ImGui::TextUnformatted(r.name.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.0f MiB", r.memory_mib);
            ImGui::TableNextColumn();
            const bool test_one = ImGui::SmallButton("Test");
            if (i == 0)
                g_rects.first_test = last_item_rect();
            if (test_one)
                m.run_test(i);
            ImGui::TableNextColumn();
            switch (r.test) {
            case TestState::not_run: ImGui::TextDisabled("not run"); break;
            case TestState::passed: ImGui::TextColored(kPassColor, "PASS  %s", r.detail.c_str()); break;
            case TestState::failed: ImGui::TextColored(kFailColor, "FAIL  %s", r.detail.c_str()); break;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

/** @brief Tela do cabo: o padrão de rede de D-040 e os comandos, só texto (a interface nunca muda a rede nem a energia). */
void cable_screen() {
    ImGui::TextWrapped("Direct cable, fixed addresses (D-040):");
    bullet("192.168.50.0/24: .1 lends its devices, .2 is the source, .3 and up are the next ones");
    ImGui::TextWrapped("The window does not change the network or the power level. Run these yourself:");
    bullet("make link-remote   (on the machine that lends devices)");
    bullet("make link-up       (on the source machine)");
    bullet("make link-status   (check the cable)");
    bullet("make serve KEY=roda.key LISTEN=192.168.50.1:7700");
}

} // namespace

const ButtonRects &button_rects() noexcept { return g_rects; }

void draw_frame(Model &m, float width, float height) {
    const float margin = 8.0f;
    const float left_w = width * 0.36f;
    ImGui::SetNextWindowPos(ImVec2(margin, margin));
    ImGui::SetNextWindowSize(ImVec2(left_w - margin, height * 0.50f - margin));
    ImGui::Begin("Connection", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    connection_screen(m);
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(margin, height * 0.50f + margin));
    ImGui::SetNextWindowSize(ImVec2(left_w - margin, height * 0.50f - 2 * margin - 30.0f));
    ImGui::Begin("Cable", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    cable_screen();
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(left_w + margin, margin));
    ImGui::SetNextWindowSize(ImVec2(width - left_w - 2 * margin, height - 2 * margin - 30.0f));
    ImGui::Begin("Devices", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
    devices_screen(m);
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(margin, height - 30.0f));
    ImGui::SetNextWindowSize(ImVec2(width - 2 * margin, 24.0f));
    ImGui::Begin("status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (m.message.empty())
        ImGui::TextDisabled("ready");
    else
        ImGui::TextColored(m.message_is_error ? kFailColor : kPassColor, "%s", m.message.c_str());
    ImGui::End();
}

} // namespace roda::gui
