/**
 * @file crypto.cpp
 * @brief Implementação de SHA-256 (FIPS 180-4, seção 6.2) e HMAC (RFC 2104).
 */
#include "crypto.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#if defined(__linux__)
#include <sys/random.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#endif
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <cpuid.h>
#include <immintrin.h>
#define RODA_HAVE_SHA_NI 1
#endif

namespace roda::transport {
namespace {

/** @brief Constantes K da FIPS 180-4, seção 4.2.2 (raízes cúbicas dos 64 primeiros primos). */
constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

/** @brief Rotação à direita de 32 bits. @param x Valor. @param n Bits (1 a 31). @return Rodado. */
constexpr uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

/** @brief Tamanho do bloco do SHA-256 e do HMAC, em bytes. */
constexpr std::size_t kBlock = 64;

/** @brief true = o teste desligou o SHA-NI (`set_sha_ni_enabled(false)`). */
std::atomic<bool> g_sha_ni_off{false};

#ifdef RODA_HAVE_SHA_NI
/** @brief Bit de SHA no EBX da folha 7 do CPUID (Intel SDM). */
constexpr unsigned kCpuidSha = 1u << 29;
/** @brief Bit de SSE4.1 no ECX da folha 1 (o `blend` e o `alignr` do código precisam de SSE4.1 e SSSE3). */
constexpr unsigned kCpuidSse41 = 1u << 19;

/** @brief Pergunta ao CPUID uma vez. @return true se a CPU tem SHA e SSE4.1. */
bool cpu_has_sha_ni() {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid(1, &a, &b, &c, &d) || !(c & kCpuidSse41))
        return false;
    if (__get_cpuid_max(0, nullptr) < 7)
        return false;
    __cpuid_count(7, 0, a, b, c, d);
    return (b & kCpuidSha) != 0;
}

/**
 * @brief Compressão do SHA-256 com as instruções SHA (a rotina de Intel, em laço de 4 rodadas por passo).
 * @param state Os 8 inteiros de estado (atualizados). @param data Blocos de 64 bytes. @param blocks Quantos blocos (1 ou mais).
 */
__attribute__((target("sha,sse4.1,ssse3"))) void compress_sha_ni(uint32_t *state, const uint8_t *data, std::size_t blocks) {
    const __m128i mask = _mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL); // bytes de cada palavra em ordem de rede
    __m128i tmp = _mm_loadu_si128(reinterpret_cast<const __m128i *>(state));
    __m128i st1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(state + 4));
    tmp = _mm_shuffle_epi32(tmp, 0xB1);          // CDAB
    st1 = _mm_shuffle_epi32(st1, 0x1B);          // EFGH
    __m128i st0 = _mm_alignr_epi8(tmp, st1, 8);  // ABEF
    st1 = _mm_blend_epi16(st1, tmp, 0xF0);       // CDGH
    for (; blocks; --blocks, data += kBlock) {
        const __m128i abef = st0, cdgh = st1;
        __m128i w[4]; // as últimas 16 palavras do cronograma, 4 por registrador
        for (int i = 0; i < 16; ++i) {
            if (i < 4) {
                w[i] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data + 16 * i)), mask);
            } else {
                __m128i t = _mm_sha256msg1_epu32(w[i & 3], w[(i + 1) & 3]);
                t = _mm_add_epi32(t, _mm_alignr_epi8(w[(i + 3) & 3], w[(i + 2) & 3], 4));
                w[i & 3] = _mm_sha256msg2_epu32(t, w[(i + 3) & 3]);
            }
            __m128i msg = _mm_add_epi32(w[i & 3], _mm_loadu_si128(reinterpret_cast<const __m128i *>(kK + 4 * i)));
            st1 = _mm_sha256rnds2_epu32(st1, st0, msg);
            msg = _mm_shuffle_epi32(msg, 0x0E);
            st0 = _mm_sha256rnds2_epu32(st0, st1, msg);
        }
        st0 = _mm_add_epi32(st0, abef);
        st1 = _mm_add_epi32(st1, cdgh);
    }
    tmp = _mm_shuffle_epi32(st0, 0x1B);          // FEBA
    st1 = _mm_shuffle_epi32(st1, 0xB1);          // DCHG
    st0 = _mm_blend_epi16(tmp, st1, 0xF0);       // DCBA
    st1 = _mm_alignr_epi8(st1, tmp, 8);          // HGFE
    _mm_storeu_si128(reinterpret_cast<__m128i *>(state), st0);
    _mm_storeu_si128(reinterpret_cast<__m128i *>(state + 4), st1);
}
#endif

} // namespace

bool sha_ni_supported() noexcept {
#ifdef RODA_HAVE_SHA_NI
    static const bool has = cpu_has_sha_ni();
    return has;
#else
    return false;
#endif
}

void set_sha_ni_enabled(bool enabled) noexcept { g_sha_ni_off.store(!enabled); }

Sha256::Sha256()
    : h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19},
      buf_{}, buf_len_(0), total_(0) {}

void Sha256::compress_blocks(const uint8_t *p, std::size_t count) {
#ifdef RODA_HAVE_SHA_NI
    if (!g_sha_ni_off.load(std::memory_order_relaxed) && sha_ni_supported()) {
        compress_sha_ni(h_, p, count);
        return;
    }
#endif
    for (; count; --count, p += kBlock) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) | (uint32_t(p[4 * i + 2]) << 8) |
               uint32_t(p[4 * i + 3]);
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + S1 + ch + kK[i] + w[i];
        const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h_[0] += a;
    h_[1] += b;
    h_[2] += c;
    h_[3] += d;
    h_[4] += e;
    h_[5] += f;
    h_[6] += g;
    h_[7] += h;
    }
}

void Sha256::update(std::span<const uint8_t> data) {
    const uint8_t *p = data.data();
    std::size_t n = data.size();
    total_ += n;
    if (buf_len_) {
        const std::size_t take = std::min(n, kBlock - buf_len_);
        std::memcpy(buf_ + buf_len_, p, take);
        buf_len_ += take;
        p += take;
        n -= take;
        if (buf_len_ == kBlock) {
            compress_blocks(buf_, 1);
            buf_len_ = 0;
        }
    }
    if (n >= kBlock) {
        const std::size_t whole = n / kBlock;
        compress_blocks(p, whole);
        p += whole * kBlock;
        n -= whole * kBlock;
    }
    if (n) {
        std::memcpy(buf_, p, n);
        buf_len_ = n;
    }
}

Digest Sha256::final() {
    const uint64_t bits = total_ * 8;
    const uint8_t one = 0x80;
    update(std::span(&one, 1));
    const uint8_t zero = 0;
    while (buf_len_ != 56)
        update(std::span(&zero, 1));
    uint8_t len[8];
    for (int i = 0; i < 8; ++i)
        len[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
    update(len);
    Digest out;
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j)
            out[4 * i + j] = static_cast<uint8_t>(h_[i] >> (24 - 8 * j));
    return out;
}

HmacSha256::HmacSha256(std::span<const uint8_t> key) {
    uint8_t k[kBlock] = {};
    if (key.size() > kBlock) {
        const Digest d = sha256(key);
        std::memcpy(k, d.data(), d.size());
    } else if (!key.empty()) {
        std::memcpy(k, key.data(), key.size());
    }
    uint8_t ikey[kBlock];
    for (std::size_t i = 0; i < kBlock; ++i) {
        ikey[i] = k[i] ^ 0x36;
        okey_[i] = k[i] ^ 0x5c;
    }
    inner_.update(ikey);
}

void HmacSha256::update(std::span<const uint8_t> data) { inner_.update(data); }

Digest HmacSha256::final() {
    const Digest in = inner_.final();
    Sha256 outer;
    outer.update(okey_);
    outer.update(in);
    return outer.final();
}

Digest sha256(std::span<const uint8_t> data) {
    Sha256 s;
    s.update(data);
    return s.final();
}

Digest hmac_sha256(std::span<const uint8_t> key, std::span<const uint8_t> data) {
    HmacSha256 h(key);
    h.update(data);
    return h.final();
}

bool equal_constant_time(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept {
    if (a.size() != b.size())
        return false;
    uint8_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    return diff == 0;
}

bool random_bytes(std::span<uint8_t> out) noexcept {
#if defined(_WIN32)
    // O gerador do sistema (CNG); não há /dev/urandom para cair de volta.
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    std::size_t done = 0;
#if defined(__linux__)
    while (done < out.size()) {
        const ssize_t r = getrandom(out.data() + done, out.size() - done, 0);
        if (r <= 0)
            break;
        done += static_cast<std::size_t>(r);
    }
    if (done == out.size())
        return true;
#endif
    std::FILE *f = std::fopen("/dev/urandom", "rb");
    if (!f)
        return false;
    const std::size_t got = std::fread(out.data() + done, 1, out.size() - done, f);
    std::fclose(f);
    return done + got == out.size();
#endif
}

} // namespace roda::transport
