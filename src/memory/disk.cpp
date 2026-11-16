/**
 * @file disk.cpp
 * @brief Medição da leitura sequencial de um arquivo (D-042); contrato em roda/disk.hpp. Camada de plataforma: POSIX aqui, Windows ainda não.
 */
#include "roda/disk.hpp"

#include <algorithm>
#include <format>

#if !defined(_WIN32)
#include <chrono>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#endif

namespace roda {

#if defined(_WIN32)

Result<DiskRead> measure_disk_read(const std::string &, bool) {
    return Status(Errc::not_supported, "disk read measurement is not implemented on Windows yet (it needs unbuffered reads); give the speed with --disk-mib-s");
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
