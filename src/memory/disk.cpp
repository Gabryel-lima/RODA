/**
 * @file disk.cpp
 * @brief Medição da leitura sequencial de um arquivo (D-042, D-049); contrato em roda/disk.hpp. Camada de plataforma: POSIX (`pread` + `posix_fadvise`) e Windows (leitura sem buffer do sistema, `FILE_FLAG_NO_BUFFERING`).
 */
#include "roda/disk.hpp"

#include <algorithm>
#include <format>

#include <chrono>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace roda {

#if defined(_WIN32)

namespace {

/** @brief Alinhamento exigido pela leitura sem buffer do sistema, em bytes (4096: múltiplo de qualquer tamanho de setor comum, 512 ou 4096). Buffer, deslocamento e tamanho de cada leitura são múltiplos disto. */
constexpr uint64_t kUnbufferedAlign = 4096;

/** @brief Fecha um HANDLE ao sair do escopo. */
struct Handle {
    HANDLE h; /**< O handle (válido). */
    /** @brief Fecha. */
    ~Handle() { ::CloseHandle(h); }
};

/** @brief Libera um buffer de VirtualAlloc ao sair do escopo. */
struct Pages {
    void *p; /**< O buffer. */
    /** @brief Libera. */
    ~Pages() { ::VirtualFree(p, 0, MEM_RELEASE); }
};

} // namespace

Result<DiskRead> measure_disk_read(const std::string &path, bool no_follow) {
    // O caminho vem em UTF-8; a API de arquivos do Windows quer UTF-16.
    const int wlen = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0);
    if (wlen <= 0)
        return Status(Errc::invalid_argument, std::format("'{}' is not a valid UTF-8 path", path));
    std::wstring wpath(static_cast<std::size_t>(wlen), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, wpath.data(), wlen);
    // NO_BUFFERING pula o cache do sistema (é o que faz a medida ser do disco e não da RAM); SEQUENTIAL_SCAN é só dica. Com `no_follow`, abre o próprio link (OPEN_REPARSE_POINT) para poder recusá-lo.
    const DWORD flags = FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN | (no_follow ? FILE_FLAG_OPEN_REPARSE_POINT : 0);
    HANDLE raw = ::CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return Status(Errc::unavailable, std::format("cannot open '{}' for reading (Windows error {})", path, ::GetLastError()));
    Handle file{raw};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!::GetFileInformationByHandle(file.h, &info))
        return Status(Errc::unavailable, std::format("cannot stat '{}'", path));
    if (no_follow && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        return Status(Errc::unavailable, std::format("'{}' is a link, and links are not followed here", path));
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 || ::GetFileType(file.h) != FILE_TYPE_DISK)
        return Status(Errc::invalid_argument, std::format("'{}' is not a regular file (give the model file itself)", path));
    const uint64_t size = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size == 0)
        return Status(Errc::invalid_argument, std::format("'{}' is empty", path));

    const unsigned windows = static_cast<unsigned>(std::min<uint64_t>(kDiskMaxWindows, (size + kDiskWindowBytes - 1) / kDiskWindowBytes));
    const uint64_t block_bytes = std::min<uint64_t>(kDiskBlockBytes, (size + kUnbufferedAlign - 1) / kUnbufferedAlign * kUnbufferedAlign); // múltiplo de kUnbufferedAlign
    void *mem = ::VirtualAlloc(nullptr, static_cast<SIZE_T>(block_bytes), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); // páginas alinhadas (4096 ou mais)
    if (mem == nullptr)
        return Status(Errc::out_of_memory, "cannot allocate the read buffer");
    Pages buf{mem};
    std::vector<double> rates;
    DiskRead out;
    for (unsigned k = 0; k < windows; ++k) {
        // Como no POSIX: janelas espalhadas e sem sobreposição (cada byte uma vez só). O início da fatia é arredondado para baixo ao alinhamento exigido; o comprimento também.
        const uint64_t slice = size / windows;
        const uint64_t offset = slice * k / kUnbufferedAlign * kUnbufferedAlign;
        const uint64_t len = std::max<uint64_t>(kUnbufferedAlign, std::min<uint64_t>(kDiskWindowBytes, slice) / kUnbufferedAlign * kUnbufferedAlign);
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t done = 0;
        while (done < len) {
            const DWORD want = static_cast<DWORD>(std::min<uint64_t>(block_bytes, len - done));
            OVERLAPPED ov{};
            const uint64_t pos = offset + done;
            ov.Offset = static_cast<DWORD>(pos & 0xFFFFFFFFull);
            ov.OffsetHigh = static_cast<DWORD>(pos >> 32);
            DWORD got = 0;
            if (!::ReadFile(file.h, buf.p, want, &got, &ov) && ::GetLastError() != ERROR_HANDLE_EOF)
                return Status(Errc::unavailable, std::format("read of '{}' failed at byte {} (Windows error {})", path, pos, ::GetLastError()));
            if (got == 0)
                break; // fim do arquivo: leitura curta é normal na última janela
            done += got;
        }
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (done == 0)
            return Status(Errc::unavailable, std::format("read of '{}' returned no data", path));
        if (sec > 0.0)
            rates.push_back(static_cast<double>(done) / sec);
        out.bytes_read += done;
    }
    if (rates.empty())
        return Status(Errc::unavailable, "the reads were too fast to time");
    std::sort(rates.begin(), rates.end());
    out.bytes_per_s = rates[rates.size() / 2];
    out.windows = windows;
    return out;
}

#else

namespace {

/** @brief Fecha um descritor ao sair do escopo. */
struct Fd {
    int fd; /**< O descritor (>= 0). */
    /** @brief Fecha. */
    ~Fd() { ::close(fd); }
};

} // namespace

Result<DiskRead> measure_disk_read(const std::string &path, bool no_follow) {
    const int raw = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | (no_follow ? O_NOFOLLOW : 0));
    if (raw < 0)
        return Status(Errc::unavailable, std::format("cannot open '{}' for reading", path));
    Fd fd{raw};
    struct stat st{};
    if (::fstat(fd.fd, &st) != 0)
        return Status(Errc::unavailable, std::format("cannot stat '{}'", path));
    if (!S_ISREG(st.st_mode))
        return Status(Errc::invalid_argument, std::format("'{}' is not a regular file (give the model file itself)", path));
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    if (size == 0)
        return Status(Errc::invalid_argument, std::format("'{}' is empty", path));

    const unsigned windows = static_cast<unsigned>(std::min<uint64_t>(kDiskMaxWindows, (size + kDiskWindowBytes - 1) / kDiskWindowBytes));
    std::vector<char> block(static_cast<std::size_t>(std::min<uint64_t>(kDiskBlockBytes, size)));
    std::vector<double> rates;
    DiskRead out;
    for (unsigned k = 0; k < windows; ++k) {
        // Janelas espalhadas e **sem sobreposição**: a k-ésima começa no início da fatia k de `windows` fatias iguais do arquivo e não passa dela, então nenhum byte é lido duas vezes
        // (reler seria ler do cache). Sem O_DIRECT, o `pread` não pede alinhamento.
        const uint64_t slice = size / windows;
        const uint64_t offset = slice * k;
        const uint64_t len = std::min<uint64_t>(kDiskWindowBytes, slice);
        // Solta o arquivo do cache do sistema (melhor esforço): sem isto a segunda leitura mediria a RAM.
        (void)::posix_fadvise(fd.fd, static_cast<off_t>(offset), static_cast<off_t>(len), POSIX_FADV_DONTNEED);
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t done = 0;
        while (done < len) {
            const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(block.size(), len - done));
            const ssize_t n = ::pread(fd.fd, block.data(), want, static_cast<off_t>(offset + done));
            if (n <= 0)
                return Status(Errc::unavailable, std::format("read of '{}' failed at byte {}", path, offset + done));
            done += static_cast<uint64_t>(n);
        }
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (sec > 0.0)
            rates.push_back(static_cast<double>(done) / sec);
        out.bytes_read += done;
    }
    if (rates.empty())
        return Status(Errc::unavailable, "the reads were too fast to time");
    std::sort(rates.begin(), rates.end());
    out.bytes_per_s = rates[rates.size() / 2];
    out.windows = windows;
    return out;
}

#endif

} // namespace roda
