#pragma once
// ============================================================================
// UNIVERSAL PURE-EXTERNAL ROOT MEMORY CLIENT (Magisk / KernelSU / APatch)
// Zero KPM / Zero Kernel Driver — Direct ARM64 svc #0 + OBF + mem_guard
// Supports ARM64 TBI/Scudo tagged pointers via canonical VA untagging
// Tier 1: Direct ARM64 svc #0 process_vm_readv/writev (zero open fd footprint)
// Tier 2: Read-only /proc/<pid>/mem pread64 fallback
// Zero libc /proc fopen/opendir hooks + zero plaintext target strings in .rodata
// ============================================================================
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#include "offsets.hpp"
#include "obf.hpp"

#ifndef AT_FDCWD
#define AT_FDCWD -100
#endif

#ifndef O_DIRECTORY
#define O_DIRECTORY 00200000
#endif

namespace raw_sys {
#if defined(__aarch64__)
    static constexpr long kSysOpenat          = 56;
    static constexpr long kSysClose           = 57;
    static constexpr long kSysGetdents64      = 61;
    static constexpr long kSysRead            = 63;
    static constexpr long kSysPread64         = 67;
    static constexpr long kSysProcessVmReadv  = 270;
    static constexpr long kSysProcessVmWritev = 271;
#elif defined(__arm__)
    static constexpr long kSysOpenat          = 322;
    static constexpr long kSysClose           = 6;
    static constexpr long kSysGetdents64      = 217;
    static constexpr long kSysRead            = 3;
    static constexpr long kSysPread64         = 180;
    static constexpr long kSysProcessVmReadv  = 376;
    static constexpr long kSysProcessVmWritev = 377;
#else
    static constexpr long kSysOpenat          = SYS_openat;
    static constexpr long kSysClose           = SYS_close;
    static constexpr long kSysGetdents64      = SYS_getdents64;
    static constexpr long kSysRead            = SYS_read;
    static constexpr long kSysPread64         = SYS_pread64;
    static constexpr long kSysProcessVmReadv  = SYS_process_vm_readv;
    static constexpr long kSysProcessVmWritev = SYS_process_vm_writev;
#endif

    static inline long sc6(long n, long a1, long a2, long a3, long a4, long a5, long a6) {
#if defined(__aarch64__)
        register long x8 __asm__("x8") = n;
        register long x0 __asm__("x0") = a1;
        register long x1 __asm__("x1") = a2;
        register long x2 __asm__("x2") = a3;
        register long x3 __asm__("x3") = a4;
        register long x4 __asm__("x4") = a5;
        register long x5 __asm__("x5") = a6;
        __asm__ volatile("svc #0"
                         : "+r"(x0)
                         : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                         : "memory", "cc");
        return x0;
#else
        return syscall(n, a1, a2, a3, a4, a5, a6);
#endif
    }

    static inline int openat_ro(const char* path, int extraFlags = 0) {
        long r = sc6(kSysOpenat, AT_FDCWD, reinterpret_cast<long>(path),
                     O_RDONLY | O_CLOEXEC | extraFlags, 0, 0, 0);
        return (r < 0) ? -1 : static_cast<int>(r);
    }

    static inline void close_fd(int fd) {
        if (fd >= 0) sc6(kSysClose, fd, 0, 0, 0, 0, 0);
    }

    static inline long read_fd(int fd, void* buf, size_t len) {
        return sc6(kSysRead, fd, reinterpret_cast<long>(buf), static_cast<long>(len), 0, 0, 0);
    }

    static inline long pread_fd(int fd, void* buf, size_t len, off64_t off) {
        return sc6(kSysPread64, fd, reinterpret_cast<long>(buf),
                   static_cast<long>(len), static_cast<long>(off), 0, 0);
    }

    static inline long getdents64_fd(int fd, void* buf, size_t len) {
        return sc6(kSysGetdents64, fd, reinterpret_cast<long>(buf), static_cast<long>(len), 0, 0, 0);
    }

    static inline long vm_readv(int pid, const struct iovec* liov, const struct iovec* riov) {
        return sc6(kSysProcessVmReadv, pid, reinterpret_cast<long>(liov), 1,
                   reinterpret_cast<long>(riov), 1, 0);
    }

    static inline long vm_writev(int pid, const struct iovec* liov, const struct iovec* riov) {
        return sc6(kSysProcessVmWritev, pid, reinterpret_cast<long>(liov), 1,
                   reinterpret_cast<long>(riov), 1, 0);
    }
}

struct linux_dirent64_raw {
    uint64_t       d_ino;
    int64_t        d_off;
    unsigned short d_reclen;
    unsigned char  d_type;
    char           d_name[];
};

static inline void wipe_mem(void* p, size_t n) {
    ::sec::wipe(p, n);
}

static inline uint64_t untag_ptr(uint64_t p) {
    // ARM64 TBI / Android Scudo / MTE puts tag bits in 56..63 while bits 48..55 remain 0.
    if ((p & 0x00FF000000000000ULL) == 0) {
        return p & 0x00FFFFFFFFFFFFFFULL;
    }
    return p;
}

static inline bool is_valid_ptr(uint64_t p) {
    uint64_t u = untag_ptr(p);
    return u > 0x10000ULL && u <= 0x00007FFFFFFFFFFFULL;
}

static inline bool same_ptr(uint64_t a, uint64_t b) {
    return untag_ptr(a) == untag_ptr(b);
}

class UniversalMemClient {
private:
    bool ephemeral_pread_mem(int pid, uint64_t addr, void* buf, size_t size) {
        char path[64];
        {
            auto fmt = OBF("/proc/%d/mem");
            snprintf(path, sizeof(path), fmt.c_str(), pid);
        }
        int fd = raw_sys::openat_ro(path, O_LARGEFILE);
        wipe_mem(path, sizeof(path));
        if (fd < 0) return false;

        long n = raw_sys::pread_fd(fd, buf, size, static_cast<off64_t>(addr));
        raw_sys::close_fd(fd);
        return (n == static_cast<long>(size));
    }

    bool validate_facade_offset(int pid, uint64_t base, uint64_t fOff, uint64_t p2Off, bool requireBaseGame) {
        if (fOff == 0) return false;
        uint64_t dc = rpm<uint64_t>(pid, base + fOff);
        if (!is_valid_ptr(dc)) return false;

        uint64_t cands[2] = { dc, rpm<uint64_t>(pid, dc) };
        for (uint64_t gf : cands) {
            if (!is_valid_ptr(gf)) continue;
            uint64_t sf = rpm<uint64_t>(pid, gf + p2Off);
            if (!is_valid_ptr(sf)) continue;
            if (!requireBaseGame) return true;
            uint64_t bg0 = rpm<uint64_t>(pid, sf);
            uint64_t bg8 = rpm<uint64_t>(pid, sf + 0x8ULL);
            if (is_valid_ptr(bg0) || is_valid_ptr(bg8)) return true;
        }
        return false;
    }

    static bool read_pid_cmdline(int pid, char out[256]) {
        out[0] = '\0';
        if (pid <= 0) return false;
        char cmdPath[64];
        {
            auto fmt = OBF("/proc/%d/cmdline");
            snprintf(cmdPath, sizeof(cmdPath), fmt.c_str(), pid);
        }
        int fd = raw_sys::openat_ro(cmdPath);
        wipe_mem(cmdPath, sizeof(cmdPath));
        if (fd < 0) return false;

        long n = raw_sys::read_fd(fd, out, 255);
        raw_sys::close_fd(fd);
        if (n <= 0) {
            out[0] = '\0';
            return false;
        }
        out[n] = '\0';
        return true;
    }

public:
    UniversalMemClient() = default;
    ~UniversalMemClient() = default;

    bool test_connection(bool& rootOut) {
        rootOut = (getuid() == 0);
        volatile uint32_t canary = 0x5A5A1234U;
        uint32_t out = 0;
        struct iovec localIov { &out, sizeof(out) };
        struct iovec remoteIov { const_cast<uint32_t*>(&canary), sizeof(canary) };
        long n = raw_sys::vm_readv(getpid(), &localIov, &remoteIov);
        if (n == static_cast<long>(sizeof(out)) && out == canary) {
            return true;
        }
        return rootOut;
    }

    GameVariant verify_pid_variant(int pid) {
        char cmdline[256];
        if (!read_pid_cmdline(pid, cmdline)) return VARIANT_NONE;

        GameVariant v = VARIANT_NONE;
        {
            auto pkgMax = OBF("com.dts.freefiremax");
            auto pkgInd = OBF("com.garena.game.ffi");
            if (strcmp(cmdline, pkgMax.c_str()) == 0) {
                v = VARIANT_FFMAX;
            } else if (strcmp(cmdline, pkgInd.c_str()) == 0) {
                v = VARIANT_FFI;
            }
        }
        wipe_mem(cmdline, sizeof(cmdline));
        return v;
    }

    int detect_game_pid(GameVariant& outVariant) {
        outVariant = VARIANT_NONE;
        int pfd = -1;
        {
            auto procPath = OBF("/proc");
            pfd = raw_sys::openat_ro(procPath.c_str(), O_DIRECTORY);
        }
        if (pfd < 0) return -1;

        char buf[4096];
        int foundPid = -1;

        while (true) {
            long nr = raw_sys::getdents64_fd(pfd, buf, sizeof(buf));
            if (nr <= 0) break;

            long pos = 0;
            while (pos < nr) {
                auto* entry = reinterpret_cast<linux_dirent64_raw*>(buf + pos);
                if (entry->d_reclen == 0) break;
                pos += entry->d_reclen;

                if (entry->d_type != 4 && entry->d_type != 0) continue; // DT_DIR=4, DT_UNKNOWN=0
                const char* dname = entry->d_name;
                if (!dname[0]) continue;

                bool allDigits = true;
                long pid = 0;
                for (const char* c = dname; *c; ++c) {
                    if (*c < '0' || *c > '9') { allDigits = false; break; }
                    pid = pid * 10 + (*c - '0');
                }
                if (!allDigits || pid <= 0) continue;

                GameVariant v = verify_pid_variant(static_cast<int>(pid));
                if (v != VARIANT_NONE) {
                    foundPid = static_cast<int>(pid);
                    outVariant = v;
                    break;
                }
            }
            if (foundPid > 0) break;
        }

        raw_sys::close_fd(pfd);
        wipe_mem(buf, sizeof(buf));
        return foundPid;
    }

    int get_pid_kpm(const char* pkg) {
        if (!pkg || !pkg[0]) return -1;
        int pfd = -1;
        {
            auto procPath = OBF("/proc");
            pfd = raw_sys::openat_ro(procPath.c_str(), O_DIRECTORY);
        }
        if (pfd < 0) return -1;

        char buf[4096];
        char cmdline[256];
        int foundPid = -1;

        while (true) {
            long nr = raw_sys::getdents64_fd(pfd, buf, sizeof(buf));
            if (nr <= 0) break;

            long pos = 0;
            while (pos < nr) {
                auto* entry = reinterpret_cast<linux_dirent64_raw*>(buf + pos);
                if (entry->d_reclen == 0) break;
                pos += entry->d_reclen;

                if (entry->d_type != 4 && entry->d_type != 0) continue;
                const char* dname = entry->d_name;
                if (!dname[0]) continue;

                bool allDigits = true;
                long pid = 0;
                for (const char* c = dname; *c; ++c) {
                    if (*c < '0' || *c > '9') { allDigits = false; break; }
                    pid = pid * 10 + (*c - '0');
                }
                if (!allDigits || pid <= 0) continue;

                if (read_pid_cmdline(static_cast<int>(pid), cmdline)) {
                    if (strcmp(cmdline, pkg) == 0) {
                        foundPid = static_cast<int>(pid);
                        break;
                    }
                }
            }
            if (foundPid > 0) break;
        }

        wipe_mem(cmdline, sizeof(cmdline));
        wipe_mem(buf, sizeof(buf));
        raw_sys::close_fd(pfd);
        return foundPid;
    }

    // Decodes GameFacade_TypeInfo BSS offset from verified method RVAs via ARM64 ADRP + LDR / ADD
    uint64_t resolve_facade_dynamic(int pid, uint64_t base, const Offsets::OffsetProfile& prof, bool requireBaseGame) {
        if (pid <= 0 || base == 0) return 0;

        for (uint64_t rva : prof.facadeMethodRvas) {
            if (rva == 0) continue;
            uint32_t insns[24]{};
            if (!read_mem(pid, base + rva, insns, sizeof(insns))) continue;

            for (int i = 0; i < 20; ++i) {
                uint32_t insn1 = insns[i];
                if ((insn1 & 0x9F000000U) != 0x90000000U) continue; // ADRP Xd, #imm
                int rd = static_cast<int>(insn1 & 0x1FU);
                if (rd == 31) continue;

                uint64_t immlo = (insn1 >> 29) & 0x3ULL;
                uint64_t immhi = (insn1 >> 5) & 0x7FFFFULL;
                int64_t  imm   = static_cast<int64_t>((immhi << 2) | immlo);
                if (imm & (1LL << 20)) imm |= ~0x1FFFFFLL;

                uint64_t pc   = base + rva + static_cast<uint64_t>(i) * 4ULL;
                int64_t  page = static_cast<int64_t>(pc & ~0xFFFULL) + (imm << 12);

                for (int j = i + 1; j < i + 6 && j < 24; ++j) {
                    uint32_t insn2 = insns[j];
                    uint64_t targetAddr = 0;

                    if ((insn2 & 0xFFC00000U) == 0xF9400000U) { // LDR Xt, [Xn, #imm12*8]
                        int rn = static_cast<int>((insn2 >> 5) & 0x1FU);
                        if (rn == rd) {
                            uint64_t imm12 = ((insn2 >> 10) & 0xFFFULL) << 3;
                            targetAddr = static_cast<uint64_t>(page) + imm12;
                        }
                    } else if ((insn2 & 0xFF800000U) == 0x91000000U) { // ADD Xd, Xn, #imm12
                        int rn = static_cast<int>((insn2 >> 5) & 0x1FU);
                        if (rn == rd) {
                            uint64_t imm12 = (insn2 >> 10) & 0xFFFULL;
                            if (insn2 & (1U << 22)) imm12 <<= 12;
                            targetAddr = static_cast<uint64_t>(page) + imm12;
                        }
                    }

                    if (targetAddr > base) {
                        uint64_t off = targetAddr - base;
                        if (off >= 0x100000ULL && off <= 0x20000000ULL) {
                            if (validate_facade_offset(pid, base, off, prof.gameFacadeP2, requireBaseGame)) {
                                return off;
                            }
                        }
                    }

                    if (static_cast<int>(insn2 & 0x1FU) == rd) {
                        break;
                    }
                }
            }
        }
        return 0;
    }

    uint64_t get_module_base(int pid, const char* modName, const Offsets::OffsetProfile* prof = nullptr) {
        if (pid <= 0 || !modName || !modName[0]) return 0;
        char mapsPath[64];
        {
            auto fmt = OBF("/proc/%d/maps");
            snprintf(mapsPath, sizeof(mapsPath), fmt.c_str(), pid);
        }

        int mfd = raw_sys::openat_ro(mapsPath);
        wipe_mem(mapsPath, sizeof(mapsPath));
        if (mfd < 0) return 0;

        char buf[8192];
        long tr = 0;
        uint64_t privCands[16]{};
        int privCount = 0;
        uint64_t allCands[16]{};
        int allCount = 0;

        auto push_unique = [](uint64_t* arr, int& cnt, uint64_t addr) {
            for (int i = 0; i < cnt; ++i) {
                if (arr[i] == addr) return;
            }
            if (cnt < 16) arr[cnt++] = addr;
        };

        auto process_line = [&](const char* line) {
            if (!strstr(line, modName)) return;
            unsigned long long start = 0, end = 0;
            char perms[8]{};
            if (sscanf(line, "%llx-%llx %4s", &start, &end, perms) != 3 || start == 0) return;
            if (perms[0] != 'r') return;

            uint64_t addr = static_cast<uint64_t>(start);
            uint32_t magic = 0;
            if (read_mem(pid, addr, &magic, sizeof(magic)) && magic == 0x464C457F) {
                push_unique(allCands, allCount, addr);
                if (perms[3] == 'p') {
                    push_unique(privCands, privCount, addr);
                }
            }
        };

        while (true) {
            long nr = raw_sys::read_fd(mfd, buf + tr, sizeof(buf) - static_cast<size_t>(tr) - 1);
            if (nr <= 0) break;
            tr += nr;
            buf[tr] = '\0';

            char* ls = buf;
            while (true) {
                char* le = ls;
                while (*le && *le != '\n') ++le;
                if (*le == '\0') break;
                *le = '\0';
                process_line(ls);
                ls = le + 1;
            }

            if (ls < buf + tr) {
                long rem = (buf + tr) - ls;
                std::memmove(buf, ls, static_cast<size_t>(rem));
                tr = rem;
            } else {
                tr = 0;
            }
        }
        if (tr > 0) {
            buf[tr] = '\0';
            process_line(buf);
        }

        raw_sys::close_fd(mfd);
        wipe_mem(buf, sizeof(buf));

        auto pick_best = [&](const uint64_t* cands, int count) -> uint64_t {
            if (count <= 0) return 0;
            const Offsets::OffsetProfile* p = prof ? prof : &Offsets::kProfileFFMax;

            if (p->facadeMethodRvas[0] != 0) {
                for (int i = 0; i < count; ++i) {
                    if (resolve_facade_dynamic(pid, cands[i], *p, true) != 0) return cands[i];
                }
                for (int i = 0; i < count; ++i) {
                    if (resolve_facade_dynamic(pid, cands[i], *p, false) != 0) return cands[i];
                }
                return 0;
            }

            const uintptr_t fOffs[2] = { p->gameFacade, p->gameFacadeAlt };
            for (int i = 0; i < count; ++i) {
                for (uintptr_t fOff : fOffs) {
                    if (validate_facade_offset(pid, cands[i], fOff, p->gameFacadeP2, false)) {
                        return cands[i];
                    }
                }
            }
            for (int i = 0; i < count; ++i) {
                for (uintptr_t fOff : fOffs) {
                    if (fOff != 0 && is_valid_ptr(rpm<uint64_t>(pid, cands[i] + fOff))) {
                        return cands[i];
                    }
                }
            }
            return 0;
        };

        if (uint64_t best = pick_best(privCands, privCount)) return best;
        if (uint64_t best = pick_best(allCands, allCount)) return best;
        if (privCount > 0) return privCands[0];
        if (allCount > 0) return allCands[0];
        return 0;
    }

    bool read_mem(int pid, uint64_t addr, void* buf, size_t size) {
        addr = untag_ptr(addr);
        if (pid <= 0 || addr < 0x10000ULL || addr > 0x00007FFFFFFFFFFFULL || !buf || size == 0) {
            return false;
        }

        // Tier 1: Direct svc #0 process_vm_readv (zero open fd footprint)
        if (sizeof(uintptr_t) >= 8 || addr <= 0xFFFFFFFFULL) {
            struct iovec localIov { buf, size };
            struct iovec remoteIov { reinterpret_cast<void*>(static_cast<uintptr_t>(addr)), size };
            long n = raw_sys::vm_readv(pid, &localIov, &remoteIov);
            if (n == static_cast<long>(size)) {
                return true;
            }
            // Use ephemeral read-only /proc/<pid>/mem fallback only when vm_readv itself is
            // blocked/unavailable (not on unmapped -EFAULT, dead -ESRCH, or partial reads).
            if (n >= 0 || n == -EFAULT || n == -ESRCH) {
                std::memset(buf, 0, size);
                return false;
            }
        }

        // Tier 2: Ephemeral read-only /proc/<pid>/mem pread64 fallback via direct svc #0 (closed immediately)
        if (ephemeral_pread_mem(pid, addr, buf, size)) {
            return true;
        }
        std::memset(buf, 0, size);
        return false;
    }

    bool write_mem(int pid, uint64_t addr, const void* buf, size_t size) {
        addr = untag_ptr(addr);
        if (pid <= 0 || addr < 0x10000000ULL || addr > 0x00007FFFFFFFFFFFULL || !buf || size == 0) {
            return false;
        }
        // Strict thread-local write guard: only explicitly authorized heap fields may be written
        if (!mem_guard::allows(addr, size)) {
            return false;
        }

        // Direct svc #0 process_vm_writev only (never opens O_RDWR /proc/<pid>/mem fd)
        if (sizeof(uintptr_t) >= 8 || addr <= 0xFFFFFFFFULL) {
            struct iovec localIov { const_cast<void*>(buf), size };
            struct iovec remoteIov { reinterpret_cast<void*>(static_cast<uintptr_t>(addr)), size };
            long n = raw_sys::vm_writev(pid, &localIov, &remoteIov);
            return (n == static_cast<long>(size));
        }
        return false;
    }

    template <typename T>
    T rpm(int pid, uint64_t addr) {
        T v{};
        read_mem(pid, addr, &v, sizeof(T));
        return v;
    }
};

using KpmClient = UniversalMemClient;
