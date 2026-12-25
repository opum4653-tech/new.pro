#pragma once
// ============================================================================
// COMPILE-TIME STRING OBFUSCATION + VOLATILE STACK WIPING + WRITE GUARD
// Ensures zero plaintext target strings in .rodata and zero lingering RAM copies
// ============================================================================
#include <cstddef>
#include <cstdint>

namespace sec {
    static inline void wipe(void* p, size_t n) {
        if (!p || n == 0) return;
        volatile uint8_t* v = reinterpret_cast<volatile uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) v[i] = 0;
    }

    template <size_t N, uint8_t K>
    struct ObfLiteral {
        char data[N];
        constexpr ObfLiteral(const char (&s)[N]) : data{} {
            for (size_t i = 0; i < N; ++i) {
                data[i] = static_cast<char>(static_cast<uint8_t>(s[i]) ^ static_cast<uint8_t>(K + i * 17U));
            }
        }
    };

    template <size_t N, uint8_t K>
    class ObfGuard {
    public:
        char buf[N];
        explicit ObfGuard(const ObfLiteral<N, K>& lit) {
            for (size_t i = 0; i < N; ++i) {
                buf[i] = static_cast<char>(static_cast<uint8_t>(lit.data[i]) ^ static_cast<uint8_t>(K + i * 17U));
            }
            buf[N - 1] = '\0';
        }
        ~ObfGuard() { wipe(buf, N); }
        ObfGuard(const ObfGuard&) = delete;
        ObfGuard& operator=(const ObfGuard&) = delete;
        const char* c_str() const { return buf; }
    };

    template <uint8_t K, size_t N>
    constexpr ObfLiteral<N, K> make_lit(const char (&s)[N]) {
        return ObfLiteral<N, K>(s);
    }
}

namespace mem_guard {
    inline thread_local uint64_t allowed_addr = 0;
    inline thread_local size_t   allowed_size = 0;

    inline bool allows(uint64_t addr, size_t size) {
        return allowed_addr != 0 && allowed_addr == addr && allowed_size == size;
    }

    struct Scope {
        Scope(uint64_t addr, size_t size) {
            allowed_addr = addr;
            allowed_size = size;
        }
        ~Scope() {
            allowed_addr = 0;
            allowed_size = 0;
        }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };
}

#define OBF_KEY(s, k) ([]() { \
    static constexpr auto _lit = ::sec::make_lit<static_cast<uint8_t>((k) | 1U)>(s); \
    return ::sec::ObfGuard<sizeof(s), static_cast<uint8_t>((k) | 1U)>(_lit); \
}())

#define OBF(s) OBF_KEY(s, (((__COUNTER__ + 1) * 73) ^ ((__LINE__ + 3) * 37) ^ 0x5A) & 0xFF)
