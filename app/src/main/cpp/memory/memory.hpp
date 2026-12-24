#pragma once
// ============================================================================
// UNIVERSAL ROOT MEMORY CLIENT (ALL ROOT PHONES: Magisk / KernelSU / APatch)
// Supports ARM64 TBI/Scudo tagged pointers via canonical VA untagging
// Primary: process_vm_readv/writev with /proc/<pid>/mem fallback
// Supports strict isolated per-package detection (FFMAX vs FFMAX India)
// ============================================================================
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#include "offsets.hpp"

#ifndef __NR_process_vm_readv
#if defined(__aarch64__)
#define __NR_process_vm_readv 270
#define __NR_process_vm_writev 271
#elif defined(__arm__)
#define __NR_process_vm_readv 376
#define __NR_process_vm_writev 377
#endif
#endif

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
    int  m_memFd = -1;
    int  m_attachedPid = -1;
    bool m_memFdWritable = false;
    bool m_openFailed = false;

    void closeHandle() {
        if (m_memFd >= 0) {
            close(m_memFd);
            m_memFd = -1;
        }
        m_attachedPid = -1;
        m_memFdWritable = false;
        m_openFailed = false;
    }

    bool ensureMemFd(int pid, bool needWrite) {
        if (pid <= 0) return false;
        if (pid == m_attachedPid && m_memFd >= 0 && (!needWrite || m_memFdWritable)) return true;
        if (pid == m_attachedPid && m_openFailed && !needWrite) return false;

        closeHandle();
        m_attachedPid = pid;

        char path[64];
        snprintf(path, sizeof(path), "/proc/%d/mem", pid);

        if (needWrite) {
            m_memFd = open(path, O_RDWR | O_LARGEFILE | O_CLOEXEC);
            if (m_memFd >= 0) {
                m_memFdWritable = true;
                return true;
            }
        } else {
            m_memFd = open(path, O_RDONLY | O_LARGEFILE | O_CLOEXEC);
            if (m_memFd >= 0) {
                m_memFdWritable = false;
                return true;
            }
        }

        m_openFailed = true;
        return false;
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

public:
    UniversalMemClient() : m_memFd(-1), m_attachedPid(-1), m_memFdWritable(false), m_openFailed(false) {}

    ~UniversalMemClient() {
        closeHandle();
    }

    bool test_connection(bool& rootOut) {
        rootOut = (getuid() == 0);
        volatile uint32_t canary = 0x5A5A1234U;
        uint32_t out = 0;
        struct iovec localIov { &out, sizeof(out) };
        struct iovec remoteIov { const_cast<uint32_t*>(&canary), sizeof(canary) };
        ssize_t n = syscall(__NR_process_vm_readv, getpid(), &localIov, 1, &remoteIov, 1, 0);
        if (n == static_cast<ssize_t>(sizeof(out)) && out == canary) {
            return true;
        }
        return rootOut;
    }

    GameVariant verify_pid_variant(int pid) {
        if (pid <= 0) return VARIANT_NONE;
        char cmdPath[64];
        snprintf(cmdPath, sizeof(cmdPath), "/proc/%d/cmdline", pid);
        int fd = open(cmdPath, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return VARIANT_NONE;

        char cmdline[256];
        ssize_t n = read(fd, cmdline, sizeof(cmdline) - 1);
        close(fd);
        if (n <= 0) return VARIANT_NONE;
        cmdline[n] = '\0';

        if (strcmp(cmdline, Offsets::kProfileFFMax.packageName) == 0) {
            return VARIANT_FFMAX;
        }
        if (strcmp(cmdline, Offsets::kProfileFFMaxIndia.packageName) == 0) {
            return VARIANT_FFI;
        }
        return VARIANT_NONE;
    }

    int detect_game_pid(GameVariant& outVariant) {
        outVariant = VARIANT_NONE;
        DIR* dir = opendir("/proc");
        if (!dir) return -1;

        struct dirent* entry;
        int foundPid = -1;

        while ((entry = readdir(dir)) != nullptr) {
            if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;

            char* endPtr = nullptr;
            long pid = strtol(entry->d_name, &endPtr, 10);
            if (*endPtr != '\0' || pid <= 0) continue;

            GameVariant v = verify_pid_variant(static_cast<int>(pid));
            if (v != VARIANT_NONE) {
                foundPid = static_cast<int>(pid);
                outVariant = v;
                break;
            }
        }
        closedir(dir);
        return foundPid;
    }

    int get_pid_kpm(const char* pkg) {
        if (!pkg || !pkg[0]) return -1;
        DIR* dir = opendir("/proc");
        if (!dir) return -1;

        struct dirent* entry;
        int foundPid = -1;

        while ((entry = readdir(dir)) != nullptr) {
            if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;

            char* endPtr = nullptr;
            long pid = strtol(entry->d_name, &endPtr, 10);
            if (*endPtr != '\0' || pid <= 0) continue;

            char cmdPath[64];
            snprintf(cmdPath, sizeof(cmdPath), "/proc/%ld/cmdline", pid);

            int fd = open(cmdPath, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                char cmdline[256];
                ssize_t n = read(fd, cmdline, sizeof(cmdline) - 1);
                close(fd);
                if (n > 0) {
                    cmdline[n] = '\0';
                    if (strcmp(cmdline, pkg) == 0) {
                        foundPid = static_cast<int>(pid);
                        break;
                    }
                }
            }
        }
        closedir(dir);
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

                    // Stop tracking this ADRP register once overwritten by another instruction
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
        snprintf(mapsPath, sizeof(mapsPath), "/proc/%d/maps", pid);

        FILE* fp = fopen(mapsPath, "re");
        if (!fp) return 0;

        char line[1024];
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

        while (fgets(line, sizeof(line), fp)) {
            if (!strstr(line, modName)) continue;
            unsigned long long start = 0, end = 0;
            char perms[8]{};
            if (sscanf(line, "%llx-%llx %4s", &start, &end, perms) != 3 || start == 0) continue;
            if (perms[0] != 'r') continue;

            uint64_t addr = static_cast<uint64_t>(start);
            uint32_t magic = 0;
            if (read_mem(pid, addr, &magic, sizeof(magic)) && magic == 0x464C457F) {
                push_unique(allCands, allCount, addr);
                if (perms[3] == 'p') {
                    push_unique(privCands, privCount, addr);
                }
            }
        }
        fclose(fp);

        auto pick_best = [&](const uint64_t* cands, int count) -> uint64_t {
            if (count <= 0) return 0;
            const Offsets::OffsetProfile* p = prof ? prof : &Offsets::kProfileFFMax;

            // Only validate using offsets/RVAs belonging to the active package profile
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

        // Tier 1: process_vm_readv (zero open fd footprint)
        if (sizeof(uintptr_t) >= 8 || addr <= 0xFFFFFFFFULL) {
            struct iovec localIov { buf, size };
            struct iovec remoteIov { reinterpret_cast<void*>(static_cast<uintptr_t>(addr)), size };
            ssize_t n = syscall(__NR_process_vm_readv, pid, &localIov, 1, &remoteIov, 1, 0);
            if (n == static_cast<ssize_t>(size)) {
                return true;
            }
        }

        // Tier 2: /proc/<pid>/mem direct pread64 fallback (canonical positive off64_t)
        if (ensureMemFd(pid, false) && m_memFd >= 0) {
            ssize_t n = pread64(m_memFd, buf, size, static_cast<off64_t>(addr));
            if (n == static_cast<ssize_t>(size)) {
                return true;
            }
            if (n < 0 && errno == EBADF) {
                closeHandle();
            }
        }
        std::memset(buf, 0, size);
        return false;
    }

    bool write_mem(int pid, uint64_t addr, const void* buf, size_t size) {
        addr = untag_ptr(addr);
        if (pid <= 0 || addr < 0x10000ULL || addr > 0x00007FFFFFFFFFFFULL || !buf || size == 0) {
            return false;
        }

        // Tier 1: process_vm_writev
        if (sizeof(uintptr_t) >= 8 || addr <= 0xFFFFFFFFULL) {
            struct iovec localIov { const_cast<void*>(buf), size };
            struct iovec remoteIov { reinterpret_cast<void*>(static_cast<uintptr_t>(addr)), size };
            ssize_t n = syscall(__NR_process_vm_writev, pid, &localIov, 1, &remoteIov, 1, 0);
            if (n == static_cast<ssize_t>(size)) {
                return true;
            }
        }

        // Tier 2: /proc/<pid>/mem pwrite64 fallback
        if (ensureMemFd(pid, true) && m_memFd >= 0) {
            ssize_t n = pwrite64(m_memFd, buf, size, static_cast<off64_t>(addr));
            if (n == static_cast<ssize_t>(size)) {
                return true;
            }
            if (n < 0 && errno == EBADF) {
                closeHandle();
            }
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
