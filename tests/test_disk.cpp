/**
 * @file test_disk.cpp
 * @brief Testes da medição de leitura de disco (::roda::measure_disk_read, D-042): a estrutura das janelas e os erros; a **velocidade** em si depende do disco e não se testa aqui.
 */
#include "check.hpp"
#include "roda/disk.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace roda;
namespace fs = std::filesystem;

/** @brief Um MiB em bytes. */
constexpr uint64_t kMiB = 1ull << 20;

/** @brief Pasta temporária do teste, vazia. @return O caminho (recriado). */
fs::path scratch_dir() {
    const fs::path d = fs::temp_directory_path() / "roda-test-disk";
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

/** @brief Cria um arquivo esparso do tamanho dado (lê como zeros, sem ocupar disco). @param path Caminho. @param bytes Tamanho. */
void make_sparse(const fs::path &path, uint64_t bytes) {
    { std::ofstream(path, std::ios::binary).put('x'); }
    fs::resize_file(path, bytes);
}

#if defined(_WIN32)

/** @brief No Windows ainda não existe: not_supported com o motivo. */
void test_not_supported() {
    const fs::path d = scratch_dir();
    make_sparse(d / "f", 1 * kMiB);
    auto r = measure_disk_read((d / "f").string());
    CHECK_ERRC(r, Errc::not_supported);
    fs::remove_all(d);
}

#else

/** @brief Arquivo de uma janela só: lido inteiro, uma janela, com velocidade positiva. */
void test_small_file() {
    const fs::path d = scratch_dir();
    make_sparse(d / "small", 5 * kMiB);
    auto r = measure_disk_read((d / "small").string());
    CHECK(r.is_ok());
    if (r.is_ok()) {
        CHECK(r.value().windows == 1);
        CHECK(r.value().bytes_read == 5 * kMiB);
        CHECK(r.value().bytes_per_s > 0.0);
    }
    fs::remove_all(d);
}

/** @brief Janelas **sem sobreposição**: um arquivo de 300 MiB dá 3 janelas de 100 MiB e nenhum byte é lido duas vezes (reler seria ler do cache). */
void test_windows_do_not_overlap() {
    const fs::path d = scratch_dir();
    make_sparse(d / "mid", 300 * kMiB);
    auto r = measure_disk_read((d / "mid").string());
    CHECK(r.is_ok());
    if (r.is_ok()) {
        CHECK(r.value().windows == 3);
        CHECK(r.value().bytes_read == 300 * kMiB);
    }
    fs::remove_all(d);
}

/** @brief Arquivo grande: no máximo ::kDiskMaxWindows janelas de ::kDiskWindowBytes, não o arquivo todo. */
void test_big_file_is_capped() {
    const fs::path d = scratch_dir();
    make_sparse(d / "big", 1024 * kMiB);
    auto r = measure_disk_read((d / "big").string());
    CHECK(r.is_ok());
    if (r.is_ok()) {
        CHECK(r.value().windows == kDiskMaxWindows);
        CHECK(r.value().bytes_read == kDiskMaxWindows * kDiskWindowBytes);
    }
    fs::remove_all(d);
}

/** @brief Erros com o código certo: não existe, é diretório, está vazio. */
void test_errors() {
    const fs::path d = scratch_dir();
    CHECK_ERRC(measure_disk_read((d / "nao-existe").string()), Errc::unavailable);
    CHECK_ERRC(measure_disk_read(d.string()), Errc::invalid_argument); // um diretório
    { std::ofstream(d / "vazio", std::ios::binary); }
    CHECK_ERRC(measure_disk_read((d / "vazio").string()), Errc::invalid_argument);
    fs::remove_all(d);
}

#endif

} // namespace

int main() {
#if defined(_WIN32)
    test_not_supported();
#else
    test_small_file();
    test_windows_do_not_overlap();
    test_big_file_is_capped();
    test_errors();
#endif
    return roda_test::finish("disk");
}
