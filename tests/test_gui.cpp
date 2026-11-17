/**
 * @file test_gui.cpp
 * @brief Testes do `roda-gui` (D-052): o modelo (formulário, conexão, teste de dispositivo) e o desenho sem janela (o quadro tem pixels de verdade).
 * @details O servidor do teste de conexão é um `roda::Server` de verdade, em processo, na porta de loopback que o sistema escolher. O desenho usa o Dear ImGui real e o rasterizador por software do projeto.
 */
#include "check.hpp"
#include "gui_model.hpp"
#include "gui_views.hpp"
#include "roda/remote.hpp"
#include "soft_render.hpp"

#include "imgui.h"

#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>

namespace {

using namespace roda;
using namespace roda::gui;

/** @brief Um servidor local de verdade e o arquivo da chave dele. */
struct LocalServer {
    std::filesystem::path dir;        /**< Pasta temporária. */
    std::string key_path;             /**< Arquivo da chave. */
    Registry reg = Registry::with_default_backends(); /**< Os dispositivos que o servidor empresta. */
    std::unique_ptr<Server> srv;      /**< O servidor (NULL depois de parar). */

    /** @brief Cria a chave e sobe o servidor. */
    LocalServer() {
        dir = std::filesystem::temp_directory_path() / "roda-test-gui";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        key_path = (dir / "k.key").string();
        CHECK_OK(create_key_file(key_path));
        auto key = load_key(key_path);
        CHECK_OK(key);
        reg.probe();
        ServerOptions o;
        o.port = 0;
        o.key = key.is_ok() ? key.value() : std::vector<uint8_t>{};
        o.io_timeout_ms = 3000;
        srv = std::make_unique<Server>(reg, o);
        CHECK_OK(srv->start());
    }
    /** @brief Para o servidor e apaga a pasta. */
    ~LocalServer() {
        srv.reset();
        std::filesystem::remove_all(dir);
    }
    /** @brief Porta do servidor. @return A porta. */
    int port() const { return srv ? srv->port() : 0; }
};

/** @brief Copia texto para um campo de tamanho fixo. @param dst Campo. @param src Texto. */
template <std::size_t N>
void set_text(char (&dst)[N], const std::string &src) {
    std::snprintf(dst, N, "%s", src.c_str());
}

/** @brief O formulário é conferido **antes** de abrir qualquer conexão: cada erro volta com `invalid_argument` e a mensagem marcada como erro, e a lista de dispositivos não muda. */
void test_form_validation() {
    Model m;
    const std::size_t before = m.rows().size();
    CHECK(before >= 1 && m.message.empty() && !m.message_is_error);
    set_text(m.form.host, "");
    CHECK_ERRC(m.connect(), Errc::invalid_argument);
    CHECK(m.message_is_error && m.message.find("host") != std::string::npos);
    set_text(m.form.host, "um host");
    CHECK_ERRC(m.connect(), Errc::invalid_argument);
    CHECK(m.message.find("host") != std::string::npos); // o erro é do host (a chave vazia daria outra mensagem)
    set_text(m.form.host, "127.0.0.1");
    for (const int port : {0, -1, 65536}) {
        m.form.port = port;
        CHECK_ERRC(m.connect(), Errc::invalid_argument);
        CHECK(m.message.find("port") != std::string::npos);
    }
    m.form.port = 7700;
    set_text(m.form.key_path, "");
    CHECK_ERRC(m.connect(), Errc::invalid_argument);
    CHECK(m.message.find("key file") != std::string::npos);
    set_text(m.form.key_path, "/nao/existe.key");
    CHECK_ERRC(m.connect(), Errc::invalid_argument);
    CHECK(m.rows().size() == before); // nada foi acrescentado
}

/** @brief Conexão de verdade: o servidor local aparece na lista; um segundo servidor ganha outro nome; um servidor que não responde não derruba nada e a mensagem diz que não veio dispositivo. */
void test_connect() {
    LocalServer s;
    Model m;
    const std::size_t before = m.rows().size();
    set_text(m.form.host, "127.0.0.1");
    m.form.port = s.port();
    set_text(m.form.key_path, s.key_path);
    CHECK_OK(m.connect());
    CHECK(!m.message_is_error && m.message.find("new device") != std::string::npos);
    CHECK(m.rows().size() > before);
    bool has_remote = false;
    for (const DeviceRow &r : m.rows())
        has_remote = has_remote || r.id.rfind("remote:", 0) == 0;
    CHECK(has_remote);
    // O mesmo servidor de novo: o segundo backend se chama remote1.
    CHECK_OK(m.connect());
    bool has_remote1 = false;
    for (const DeviceRow &r : m.rows())
        has_remote1 = has_remote1 || r.id.rfind("remote1:", 0) == 0;
    CHECK(has_remote1);
    // Servidor parado: o formulário está certo, então não é erro de formulário, mas não vem dispositivo e a mensagem diz isso.
    const int dead_port = s.port();
    s.srv.reset();
    const std::size_t with_remotes = m.rows().size();
    m.form.port = dead_port;
    CHECK_OK(m.connect());
    CHECK(m.message_is_error && m.message.find("no new device") != std::string::npos);
    CHECK(m.rows().size() <= with_remotes); // os remotos antigos também caíram no probe: nunca cresce
}

/** @brief Teste de dispositivo: a CPU passa, o resultado traz o tempo; índice fora da faixa não faz nada; depois de `Test all`, a mensagem conta os que passaram; um remoto que caiu **falha** com a mensagem do erro (nunca vira "passou"). */
void test_device_tests() {
    LocalServer s;
    Model m;
    CHECK(m.rows()[0].test == TestState::not_run && m.rows()[0].detail.empty());
    m.run_test(0);
    CHECK(m.rows()[0].test == TestState::passed && m.rows()[0].detail.find("ms") != std::string::npos);
    const auto copy = m.rows();
    m.run_test(9999); // fora da faixa
    CHECK(m.rows().size() == copy.size() && m.rows()[0].test == copy[0].test);
    set_text(m.form.host, "127.0.0.1");
    m.form.port = s.port();
    set_text(m.form.key_path, s.key_path);
    CHECK_OK(m.connect());
    m.run_all_tests();
    std::size_t passed = 0;
    for (const DeviceRow &r : m.rows())
        passed += r.test == TestState::passed ? 1 : 0;
    CHECK(passed == m.rows().size() && !m.message_is_error);
    CHECK(m.message == std::format("{} of {} device(s) passed the test", passed, m.rows().size()));
    // O servidor cai: o dispositivo remoto falha no teste, com o motivo, e a mensagem de "Test all" vira erro.
    s.srv.reset();
    m.run_all_tests();
    std::size_t failed = 0;
    for (const DeviceRow &r : m.rows())
        if (r.test == TestState::failed) {
            ++failed;
            CHECK(!r.detail.empty() && r.id.rfind("remote", 0) == 0);
        }
    CHECK(failed >= 1 && m.message_is_error);
    // refresh: o servidor sumiu, os remotos saem da tabela e os resultados somem.
    m.refresh();
    for (const DeviceRow &r : m.rows())
        CHECK(r.test == TestState::not_run && r.id.rfind("remote", 0) != 0);
}

/** @brief Desenha `frames` quadros sem janela e rasteriza o último. @param m Modelo. @param frames Quadros. @param w Largura. @param h Altura. @return A imagem. */
Image draw(Model &m, int frames, int w, int h) {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->AddFontDefault();
    unsigned char *px = nullptr;
    int aw = 0, ah = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &aw, &ah);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    Image img;
    for (int f = 0; f < frames; ++f) {
        io.DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        draw_frame(m, static_cast<float>(w), static_cast<float>(h));
        ImGui::Render();
        if (f + 1 == frames)
            img = render(ImGui::GetDrawData(), px, aw, ah, 0x20242cffu);
    }
    ImGui::DestroyContext();
    return img;
}

/** @brief Conta os pixels que têm a cor de `kPassColor` (verde) e de `kFailColor` (vermelho), aproximada. @param img A imagem. @param green Recebe os verdes. @param red Recebe os vermelhos. */
void count_colors(const Image &img, std::size_t &green, std::size_t &red) {
    green = red = 0;
    for (std::size_t i = 0; i < img.rgba.size(); i += 4) {
        const int r = img.rgba[i], g = img.rgba[i + 1], b = img.rgba[i + 2];
        if (g > 180 && r < 120 && b < 120)
            ++green;
        if (r > 200 && g < 100 && b < 100)
            ++red;
    }
}

/** @brief O desenho: o quadro tem o tamanho pedido e pixels de várias cores (não é uma tela em branco); depois de testar, aparece **verde** (PASS) que antes não havia; depois de um erro de conexão aparece **vermelho**; o PPM gravado tem o cabeçalho e o tamanho certos. */
void test_drawing() {
    Model m;
    const Image before = draw(m, 3, 1100, 620);
    CHECK(before.width == 1100 && before.height == 620 && before.rgba.size() == 1100u * 620u * 4u);
    std::size_t green0 = 0, red0 = 0;
    count_colors(before, green0, red0);
    CHECK(green0 == 0 && red0 == 0); // nada testado, nenhum erro: nem verde nem vermelho
    std::size_t differing = 0; // pixels diferentes do fundo
    for (std::size_t i = 0; i < before.rgba.size(); i += 4)
        if (before.rgba[i] != 0x20 || before.rgba[i + 1] != 0x24 || before.rgba[i + 2] != 0x2c)
            ++differing;
    CHECK(differing > 20000); // janelas, botões e texto cobrem bem mais que isso
    m.run_all_tests();
    const Image after = draw(m, 3, 1100, 620);
    std::size_t green1 = 0, red1 = 0;
    count_colors(after, green1, red1);
    CHECK(green1 > 100 && red1 == 0); // o texto "PASS" e a mensagem de estado
    set_text(m.form.key_path, "/nao/existe.key");
    (void)m.connect();
    const Image error = draw(m, 3, 1100, 620);
    std::size_t green2 = 0, red2 = 0;
    count_colors(error, green2, red2);
    CHECK(red2 > 100); // a mensagem de erro é vermelha
    // Tamanhos diferentes: a imagem acompanha a janela.
    const Image small = draw(m, 2, 640, 400);
    CHECK(small.width == 640 && small.height == 400);
    // PPM.
    const std::string path = (std::filesystem::temp_directory_path() / "roda-test-gui.ppm").string();
    CHECK(write_ppm(small, path));
    std::ifstream in(path, std::ios::binary);
    std::string head;
    std::getline(in, head);
    std::string dims;
    std::getline(in, dims);
    CHECK(head == "P6" && dims == "640 400");
    CHECK(std::filesystem::file_size(path) == head.size() + 1 + dims.size() + 1 + 4 + 640u * 400u * 3u); // "255\n" são 4 bytes
    std::filesystem::remove(path);
    CHECK(!write_ppm(small, "/nao/existe/x.ppm"));
}

/** @brief Um contexto do ImGui que dura vários quadros, para simular o mouse. */
struct Ui {
    static constexpr int kW = 1100; /**< Largura da janela do teste. */
    static constexpr int kH = 620;  /**< Altura da janela do teste. */
    Image last;                     /**< O último quadro rasterizado. */
    unsigned char *px = nullptr;    /**< Atlas da fonte. */
    int aw = 0, ah = 0;             /**< Tamanho do atlas. */

    /** @brief Cria o contexto. */
    Ui() {
        ImGui::CreateContext();
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        io.Fonts->AddFontDefault();
        io.Fonts->GetTexDataAsRGBA32(&px, &aw, &ah);
        io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    }
    /** @brief Destrói o contexto. */
    ~Ui() { ImGui::DestroyContext(); }
    /** @brief Um quadro. @param m Modelo. */
    void frame(Model &m) {
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2(kW, kH);
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        draw_frame(m, kW, kH);
        ImGui::Render();
        last = render(ImGui::GetDrawData(), px, aw, ah, 0x20242cffu);
    }
    /** @brief Deixa o layout assentar (a tabela precisa de dois quadros). @param m Modelo. */
    void settle(Model &m) {
        frame(m);
        frame(m);
    }
    /** @brief Clica no centro de um retângulo: o ponteiro vai até lá, aperta e solta, em quadros separados. @param m Modelo. @param r O retângulo. */
    void click(Model &m, const Rect &r) {
        ImGuiIO &io = ImGui::GetIO();
        io.AddMousePosEvent(r.cx(), r.cy());
        frame(m);
        io.AddMouseButtonEvent(0, true);
        frame(m);
        io.AddMouseButtonEvent(0, false);
        frame(m);
        frame(m);
    }
};

/** @brief Os botões da tela fazem o que dizem, de verdade (clique simulado no ImGui): "Test all" testa todos; o "Test" de uma linha testa só aquela; "Refresh" limpa os resultados; "Connect" com a chave errada mostra o erro. */
void test_buttons() {
    Model m;
    Ui ui;
    ui.settle(m);
    const ButtonRects r = button_rects();
    CHECK(r.test_all.x1 > r.test_all.x0 && r.connect.x1 > r.connect.x0 && r.refresh.x1 > r.refresh.x0 && r.first_test.x1 > r.first_test.x0);
    for (const DeviceRow &row : m.rows())
        CHECK(row.test == TestState::not_run);
    ui.click(m, r.first_test); // só a primeira linha
    CHECK(m.rows()[0].test == TestState::passed);
    CHECK(m.rows().size() < 2 || m.rows()[1].test == TestState::not_run);
    ui.click(m, r.test_all);
    for (const DeviceRow &row : m.rows())
        CHECK(row.test == TestState::passed);
    CHECK(m.message.find("passed the test") != std::string::npos);
    ui.click(m, r.refresh);
    for (const DeviceRow &row : m.rows())
        CHECK(row.test == TestState::not_run);
    ui.click(m, r.connect); // o formulário padrão não tem chave: erro
    CHECK(m.message_is_error && m.message.find("key file") != std::string::npos);
    ui.settle(m);
}

/** @brief O rasterizador, com desenhos conhecidos: um retângulo vermelho **recortado** só aparece dentro do recorte; um retângulo com alfa 50% **mistura** com o fundo; as coordenadas e as cores saem nos pixels certos. */
void test_renderer() {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->AddFontDefault();
    unsigned char *px = nullptr;
    int aw = 0, ah = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &aw, &ah);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    io.DisplaySize = ImVec2(200, 120);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(ImVec2(20, 20), ImVec2(40, 40), true);
    dl->AddRectFilled(ImVec2(10, 10), ImVec2(60, 60), IM_COL32(255, 0, 0, 255)); // vermelho, recortado em (20,20)-(40,40)
    dl->PopClipRect();
    dl->AddRectFilled(ImVec2(100, 10), ImVec2(140, 50), IM_COL32(0, 0, 255, 128)); // azul com alfa 50%
    ImGui::Render();
    const Image img = render(ImGui::GetDrawData(), px, aw, ah, 0x000000ffu); // fundo preto
    ImGui::DestroyContext();
    auto at = [&](int x, int y, int c) { return static_cast<int>(img.rgba[(static_cast<std::size_t>(y) * 200 + static_cast<std::size_t>(x)) * 4 + static_cast<std::size_t>(c)]); };
    CHECK(img.width == 200 && img.height == 120);
    CHECK(at(30, 30, 0) == 255 && at(30, 30, 1) == 0 && at(30, 30, 2) == 0); // dentro do recorte: vermelho
    // Fora do recorte **por um lado de cada vez**, mas dentro do retângulo: fundo.
    CHECK(at(15, 30, 0) == 0); // à esquerda
    CHECK(at(30, 15, 0) == 0); // acima
    CHECK(at(50, 30, 0) == 0); // à direita
    CHECK(at(30, 50, 0) == 0); // abaixo
    CHECK(at(120, 30, 2) >= 126 && at(120, 30, 2) <= 130 && at(120, 30, 0) == 0); // 50% de azul sobre preto, **na diagonal** do retângulo: um triângulo só, não dois
    CHECK(at(130, 20, 2) >= 126 && at(130, 20, 2) <= 130);                        // e fora da diagonal, igual
    CHECK(at(5, 5, 0) == 0 && at(5, 5, 1) == 0 && at(5, 5, 2) == 0);         // o fundo
    CHECK(at(30, 30, 3) == 255);                                              // sempre opaco
}

} // namespace

int main() {
    test_form_validation();
    test_connect();
    test_device_tests();
    test_drawing();
    test_buttons();
    test_renderer();
    return roda_test::finish("gui");
}
