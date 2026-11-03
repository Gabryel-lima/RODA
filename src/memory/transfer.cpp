/**
 * @file transfer.cpp
 * @brief Implementação de ::roda::transfer.
 */
#include "roda/transfer.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <new>
#include <vector>

namespace roda {

Result<TransferStats> transfer(const Buffer &src, std::size_t src_offset, Buffer &dst, std::size_t dst_offset,
                               std::size_t bytes, std::size_t chunk_bytes) {
    if (chunk_bytes == 0)
        return Status(Errc::invalid_argument, "transfer com pedaço de 0 bytes");
    if (src_offset > src.size() || bytes > src.size() - src_offset)
        return Status(Errc::invalid_argument, std::format("transfer: [{}, +{}) fora da origem de {} bytes", src_offset,
                                                          bytes, src.size()));
    if (dst_offset > dst.size() || bytes > dst.size() - dst_offset)
        return Status(Errc::invalid_argument, std::format("transfer: [{}, +{}) fora do destino de {} bytes",
                                                          dst_offset, bytes, dst.size()));
    TransferStats st;
    if (bytes == 0)
        return st;
    const auto t0 = std::chrono::steady_clock::now();
    Device *from = src.owner();
    Device *to = dst.owner();
    if (from == to) {
        if (Status s = from->copy(src, src_offset, dst, dst_offset, bytes); !s.is_ok())
            return s;
        st.chunks = 1;
    } else {
        st.via_host = true;
        std::vector<std::byte> bounce;
        try {
            bounce.resize(std::min(chunk_bytes, bytes));
        } catch (const std::bad_alloc &) {
            return Status(Errc::out_of_memory, "transfer: RAM do host recusou o buffer intermediário");
        }
        for (std::size_t done = 0; done < bytes;) {
            const std::size_t n = std::min(bounce.size(), bytes - done);
            std::span<std::byte> part(bounce.data(), n);
            if (Status s = from->read(src, src_offset + done, part); !s.is_ok())
                return Status(s.code(), std::format("transfer: leitura de {}: {}", from->info().id, s.message()));
            if (Status s = to->write(dst, dst_offset + done, part); !s.is_ok())
                return Status(s.code(), std::format("transfer: escrita em {}: {}", to->info().id, s.message()));
            done += n;
            ++st.chunks;
        }
    }
    st.bytes = bytes;
    st.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return st;
}

} // namespace roda
