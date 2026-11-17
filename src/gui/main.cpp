/**
 * @file main.cpp
 * @brief `roda-gui` (D-037, D-052): a interface gráfica do RODA. **Nesta versão só roda sem janela** (`--headless`): desenha os quadros com o Dear ImGui, rasteriza por software e grava uma captura em PPM.
 * @details O que falta é a janela de verdade (GLFW + OpenGL 3 no Linux, Win32 + Direct3D 11 no Windows, D-037): nenhum dos dois foi escrito nem testado aqui (este ambiente não tem tela). Sem `--headless` o programa diz isso e sai com 1.
 */
#include "gui_model.hpp"
#include "gui_views.hpp"
#include "soft_render.hpp"

#include "imgui.h"

#include <charconv>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

namespace {

/** @brief Texto do `--help`. */
constexpr const char *kUsage =
    "roda-gui: the RODA graphical interface (Dear ImGui)\n"
    "\n"
    "Usage: roda-gui --headless [--frames N] [--width W] [--height H] [--out FILE.ppm]\n"
    "                [--host H] [--port P] [--key-file PATH] [--action none|connect|test-all]\n"
    "\n"
    "  --headless        draw without a window and save a screenshot (this build has no window backend yet)\n"
    "  --frames N        frames to draw, 1 to 1000 (default 3; the table lays out from the second one)\n"
    "  --width W         image width in pixels, 320 to 4096 (default 1100)\n"
    "  --height H        image height in pixels, 240 to 4096 (default 620)\n"
    "  --out FILE.ppm    where to save the last frame as a PPM image (default: do not save)\n"
    "  --host H, --port P, --key-file PATH    fill in the connection form (defaults 127.0.0.1, 7700, empty)\n"
    "  --action A        what to do before drawing: none (default), connect (press Connect), test-all (press Test all)\n"
    "  -h, --help        this text\n"
    "\n"
    "Exit: 0 ok; 1 the action failed or the image could not be saved, or no --headless; 2 wrong use.\n";

/** @brief Maior número de quadros. */
constexpr unsigned kMaxFrames = 1000;

/** @brief Lê um inteiro sem sinal de `s` na faixa [lo, hi]. @param s Texto. @param lo Mínimo. @param hi Máximo. @param[out] v Recebe o valor. @return true se o texto inteiro é um inteiro na faixa. */
bool parse_range(const char *s, unsigned lo, unsigned hi, unsigned &v) {
    if (s == nullptr)
        return false;
    const std::string_view t(s);
    unsigned x = 0;
    const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), x);
    if (t.empty() || ec != std::errc{} || end != t.data() + t.size() || x < lo || x > hi)
        return false;
    v = x;
    return true;
}

/** @brief Erro de uso. @param msg A mensagem. @return 2. */
int usage_error(const std::string &msg) {
    std::fprintf(stderr, "roda-gui: %s\n(see 'roda-gui --help')\n", msg.c_str());
    return 2;
}

} // namespace

int main(int argc, char **argv) {
    bool headless = false;
    unsigned frames = 3, width = 1100, height = 620, port = 7700;
    std::string out, host = "127.0.0.1", key_file, action = "none";
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto value = [&]() -> const char * { return i + 1 < argc ? argv[++i] : nullptr; };
        if (a == "-h" || a == "--help") {
            std::fputs(kUsage, stdout);
            return 0;
        } else if (a == "--headless") {
            headless = true;
        } else if (a == "--frames") {
            if (!parse_range(value(), 1, kMaxFrames, frames))
                return usage_error("--frames needs a number from 1 to 1000");
        } else if (a == "--width") {
            if (!parse_range(value(), 320, 4096, width))
                return usage_error("--width needs a number from 320 to 4096");
        } else if (a == "--height") {
            if (!parse_range(value(), 240, 4096, height))
                return usage_error("--height needs a number from 240 to 4096");
        } else if (a == "--port") {
            if (!parse_range(value(), 1, 65535, port))
                return usage_error("--port needs a number from 1 to 65535");
        } else if (a == "--out" || a == "--host" || a == "--key-file" || a == "--action") {
            const char *v = value();
            if (v == nullptr || *v == '\0')
                return usage_error(std::format("{} needs a value", a));
            (a == "--out" ? out : a == "--host" ? host : a == "--key-file" ? key_file : action) = v;
        } else {
            return usage_error(std::format("unknown argument '{}'", a));
        }
    }
    if (action != "none" && action != "connect" && action != "test-all")
        return usage_error("--action is none, connect or test-all");
    if (action == "connect" && key_file.empty())
        return usage_error("--action connect needs --key-file");
    if (!headless) {
        std::fprintf(stderr, "roda-gui: this build has no window backend yet (D-052): only --headless works\n");
        std::fprintf(stderr, "roda-gui: hint: roda-gui --headless --out shot.ppm  draws the screens without a window and saves a screenshot\n");
        return 1;
    }

    roda::gui::Model model;
    std::snprintf(model.form.host, sizeof model.form.host, "%s", host.c_str());
    model.form.port = static_cast<int>(port);
    std::snprintf(model.form.key_path, sizeof model.form.key_path, "%s", key_file.c_str());
    int rc = 0;
    if (action == "connect") {
        if (!model.connect().is_ok())
            rc = 1;
    } else if (action == "test-all") {
        model.run_all_tests();
        for (const roda::gui::DeviceRow &r : model.rows())
            if (r.test != roda::gui::TestState::passed)
                rc = 1;
    }

    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.Fonts->AddFontDefault();
    unsigned char *pixels = nullptr;
    int atlas_w = 0, atlas_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlas_w, &atlas_h);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    roda::gui::Image img;
    for (unsigned f = 0; f < frames; ++f) {
        io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        roda::gui::draw_frame(model, static_cast<float>(width), static_cast<float>(height));
        ImGui::Render();
        if (f + 1 == frames)
            img = roda::gui::render(ImGui::GetDrawData(), pixels, atlas_w, atlas_h, 0x20242cffu);
    }
    ImGui::DestroyContext();
    std::printf("drew %u frame(s) of %ux%u; %zu device(s) in the table\n", frames, width, height, model.rows().size());
    if (!out.empty()) {
        if (!roda::gui::write_ppm(img, out)) {
            std::fprintf(stderr, "roda-gui: cannot write '%s'\n", out.c_str());
            return 1;
        }
        std::printf("saved %s\n", out.c_str());
    }
    return rc;
}
