/**
 * @file common.hpp
 * @brief Peças comuns aos programas de medição de `examples/`: relógio, mediana, opções e registro com remotos.
 */
#pragma once

#include "roda/dtype.hpp"
#include "roda/registry.hpp"
#include "roda/remote.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace roda_examples {

/** @brief Maior número de repetições aceito em `--repeat`. */
inline constexpr long kMaxRepeat = 100;

/** @brief Opções comuns de linha de comando. */
struct Options {
    std::vector<std::string> remotes; /**< Servidores `HOST:PORTA` a acrescentar. */
    std::string key_file = "roda.key"; /**< Chave compartilhada dos servidores. */
    long repeat = 3;                   /**< Rodadas medidas (1 a ::roda_examples::kMaxRepeat), depois de 1 de aquecimento. */
    bool all_devices = false;          /**< true inclui a CPU e os drivers por software. */
    long size = 0;                     /**< Tamanho do problema (`--dim` ou `--batch`); 0 = o padrão do programa. */
    roda::DType dtype = roda::DType::f32; /**< Tipo dos elementos (`--dtype`, só nos programas que o aceitam; D-026). */
};

/** @brief Instante atual de um relógio monotônico. @return Milissegundos (só diferenças têm sentido). */
inline double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Mediana de uma amostra. @param v Valores (cópia, é ordenada). @return A mediana; 0 se vazia. */
inline double median(std::vector<double> v) {
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

/**
 * @brief Lê um inteiro de uma opção, conferindo a faixa.
 * @param text Texto do argumento. @param lo Menor valor aceito. @param hi Maior valor aceito.
 * @param out Recebe o valor.
 * @return true se era um inteiro dentro da faixa.
 */
inline bool parse_long(const char *text, long lo, long hi, long &out) {
    char *end = nullptr;
    const long v = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || v < lo || v > hi)
        return false;
    out = v;
    return true;
}

/**
 * @brief Lê as opções comuns; sai do processo com 2 em uso errado e com 0 em `--help`.
 * @param argc Contagem de argumentos. @param argv Argumentos.
 * @param usage Texto de ajuda do programa (em inglês, D-004).
 * @param size_flag Nome da opção de tamanho (`--dim` ou `--batch`).
 * @param size_lo Menor tamanho aceito. @param size_hi Maior tamanho aceito.
 * @param accepts_dtype true se o programa aceita `--dtype f32|f16|bf16`; false trata `--dtype` como opção desconhecida.
 * @return As opções lidas.
 */
inline Options parse_options(int argc, char **argv, const char *usage, const char *size_flag, long size_lo, long size_hi,
                             bool accepts_dtype = false) {
    Options o;
    const auto die = [&](const std::string &why) {
        std::fprintf(stderr, "%s: %s\n\n%s", argv[0], why.c_str(), usage);
        std::exit(2);
    };
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto value = [&]() -> const char * {
            if (i + 1 >= argc)
                die(a + " needs a value");
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            std::fputs(usage, stdout);
            std::exit(0);
        } else if (a == "--remote") {
            o.remotes.emplace_back(value());
        } else if (a == "--key-file") {
            o.key_file = value();
        } else if (a == "--repeat") {
            if (!parse_long(value(), 1, kMaxRepeat, o.repeat))
                die(std::format("--repeat needs a number from 1 to {}", kMaxRepeat));
        } else if (a == size_flag) {
            if (!parse_long(value(), size_lo, size_hi, o.size))
                die(std::format("{} needs a number from {} to {}", size_flag, size_lo, size_hi));
        } else if (a == "--all-devices") {
            o.all_devices = true;
        } else if (a == "--dtype" && accepts_dtype) {
            const std::string v = value();
            if (v == "f32")
                o.dtype = roda::DType::f32;
            else if (v == "f16")
                o.dtype = roda::DType::f16;
            else if (v == "bf16")
                o.dtype = roda::DType::bf16;
            else
                die("--dtype needs f32, f16 or bf16");
        } else {
            die("unknown option: " + a);
        }
    }
    return o;
}

/**
 * @brief Monta o registro com os backends locais e os servidores pedidos, já sondado.
 * @param o Opções (servidores, chave).
 * @param reg Recebe o registro.
 * @return false (com a mensagem em stderr) se a chave não pôde ser lida ou um `HOST:PORTA` é inválido.
 */
inline bool open_registry(const Options &o, roda::Registry &reg) {
    reg = roda::Registry::with_default_backends();
    for (std::size_t i = 0; i < o.remotes.size(); ++i) {
        const std::string &r = o.remotes[i];
        const std::size_t colon = r.rfind(':');
        long port = 0;
        if (colon == std::string::npos || colon == 0 || !parse_long(r.c_str() + colon + 1, 1, 65535, port)) {
            std::fprintf(stderr, "--remote needs HOST:PORT, got '%s'\n", r.c_str());
            return false;
        }
        auto key = roda::load_key(o.key_file);
        if (!key.is_ok()) {
            std::fprintf(stderr, "%s\n", key.status().to_string().c_str());
            return false;
        }
        roda::RemoteConfig rc;
        rc.name = i == 0 ? "remote" : std::format("remote{}", i);
        rc.host = r.substr(0, colon);
        rc.port = static_cast<uint16_t>(port);
        rc.key = std::move(key.value());
        rc.timeout_ms = 120000; // lotes grandes por rede lenta
        reg.add(roda::make_remote_backend(std::move(rc)));
    }
    reg.probe();
    return true;
}

/**
 * @brief Diz se um dispositivo entra na medição.
 * @param d O dispositivo. @param all_devices true aceita também CPU e drivers por software.
 * @param dtype O tipo medido: só entra quem anuncia o gemm nele.
 * @return true se anuncia o gemm no tipo e, sem `all_devices`, é uma GPU de verdade.
 */
inline bool eligible(const roda::Device &d, bool all_devices, roda::DType dtype = roda::DType::f32) {
    const roda::DeviceInfo &i = d.info();
    const bool has = dtype == roda::DType::f32 ? i.has_gemm : (dtype == roda::DType::f16 ? i.has_gemm_f16 : i.has_gemm_bf16);
    return has && (all_devices || !(i.is_software || i.type == roda::DeviceType::cpu));
}

} // namespace roda_examples
