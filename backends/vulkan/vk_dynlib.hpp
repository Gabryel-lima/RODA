/**
 * @file vk_dynlib.hpp
 * @brief Abre o loader do Vulkan na hora (`dlopen` no Linux, `LoadLibrary` no Windows); camada de plataforma do backend Vulkan (D-036, D-043).
 * @details Interno ao backend Vulkan: o `#ifdef _WIN32` do backend mora só aqui. O programa nunca é ligado contra o loader: sem ele, o
 * backend responde ::roda::Errc::unavailable com o motivo (D-003).
 *
 * **Windows e a busca da DLL (decisão D-043):** com o nome padrão (`vulkan-1.dll`) a busca é só em `System32`
 * (`LOAD_LIBRARY_SEARCH_SYSTEM32`), nunca na pasta atual nem na do programa: sem isso, uma `vulkan-1.dll` plantada ao lado do `roda.exe`
 * seria carregada e executada. Com `RODA_VULKAN_LIBRARY` o usuário escolhe o caminho e o sistema o abre como foi dado (mesma confiança do Linux).
 */
#pragma once

#include <format>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace roda {
namespace vk_dynlib {

#if defined(_WIN32)
/** @brief Loader padrão no Windows (instalado em `System32` pelo driver da placa ou pelo Vulkan Runtime). */
constexpr const char *kDefaultLoader = "vulkan-1.dll";
#else
/** @brief Loader padrão no Linux. */
constexpr const char *kDefaultLoader = "libvulkan.so.1";
#endif

#if defined(_WIN32)
namespace {

/**
 * @brief Texto em inglês de um código de erro do Windows.
 * @param code Resultado de `GetLastError()`.
 * @return A mensagem do sistema sem o fim de linha, ou "error N" se o sistema não tem texto.
 */
inline std::string win_error_text(DWORD code) {
    char buf[256];
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code,
                             MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), buf, sizeof buf, nullptr);
    while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == ' '))
        --n;
    if (n == 0)
        return std::format("error {}", code);
    return std::format("{} (error {})", std::string(buf, n), code);
}

/**
 * @brief Converte UTF-8 para UTF-16.
 * @param s Texto em UTF-8, terminado em zero.
 * @return O texto em UTF-16, ou vazio se não for UTF-8 válido.
 */
inline std::wstring widen(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
    if (n <= 1)
        return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w.data(), n) <= 0)
        return {};
    w.resize(static_cast<size_t>(n) - 1); // tira o zero final
    return w;
}

} // namespace
#endif

/**
 * @brief Abre a biblioteca do loader.
 * @param path Caminho ou nome da biblioteca; NULL ou vazio = o padrão (::kDefaultLoader).
 * @param error Recebe o motivo em inglês quando devolve NULL; não é mexido se abrir.
 * @return O handle da biblioteca, ou NULL se não abriu.
 */
inline void *open(const char *path, std::string &error) {
    const bool use_default = !path || !*path;
#if defined(_WIN32)
    std::wstring w = widen(use_default ? kDefaultLoader : path);
    if (w.empty()) {
        error = "the path is not valid UTF-8";
        return nullptr;
    }
    HMODULE h = use_default ? LoadLibraryExW(w.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : LoadLibraryW(w.c_str());
    if (!h) {
        error = win_error_text(GetLastError());
        return nullptr;
    }
    return reinterpret_cast<void *>(h);
#else
    void *h = dlopen(use_default ? kDefaultLoader : path, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char *err = dlerror();
        error = err ? err : "?";
    }
    return h;
#endif
}

/**
 * @brief Procura um símbolo exportado.
 * @param lib Handle devolvido por ::open; não NULL.
 * @param name Nome do símbolo, terminado em zero.
 * @return O endereço, ou NULL se a biblioteca não exporta o símbolo.
 */
inline void *symbol(void *lib, const char *name) {
#if defined(_WIN32)
    return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

/**
 * @brief Fecha a biblioteca.
 * @param lib Handle devolvido por ::open; NULL não faz nada.
 */
inline void close(void *lib) {
    if (!lib)
        return;
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(lib));
#else
    dlclose(lib);
#endif
}

} // namespace vk_dynlib
} // namespace roda
