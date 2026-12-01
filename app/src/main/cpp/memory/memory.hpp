#pragma once
// ============================================================================
// UNIVERSAL ROOT MEMORY CLIENT (ALL ROOT PHONES: Magisk / KernelSU / APatch)
// Supports ARM64 TBI/Scudo tagged pointers via canonical VA untagging
// Primary: process_vm_readv/writev (matching STORM_MODS/pewpew) with /proc/<pid>/mem fallback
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
    bool m_openFailed = false;

    void closeHandle() {
        if (m_memFd >= 0) {
            close(m_memFd);
            m_memFd = -1;
        }
        m_attachedPid = -1;
        m_openFailed = false;
    }

    bool ensureMemFd(int pid, bool needWrite) {
        if (pid <= 0) return false;
        if (pid == m_attachedPid && m_memFd >= 0) return true;
        if (pid == m_attachedPid && m_openFailed) return false;

        closeHandle();
        m_attachedPid = pid;

        char path[64];
        snprintf(path, sizeof(path), "/proc/%d/mem", pid);

        m_memFd = open(path, O_RDWR | O_LARGEFILE | O_CLOEXEC);
        if (m_memFd >= 0) return true;

        if (!needWrite) {
            m_memFd = open(path, O_RDONLY | O_LARGEFILE | O_CLOEXEC);
            if (m_memFd >= 0) return true;
        }

        m_openFailed = true;
        return false;
    }

public:
    UniversalMemClient() : m_memFd(-1), m_attachedPid(-1), m_openFailed(false) {}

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

    uint64_t get_module_base(int pid, const char* modName) {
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
            const uintptr_t fOffs[2] = { Offsets::Base::GameFacade, Offsets::Base::GameFacade_Alt };

            // Pass 1: Verify full GameFacade -> StaticFields chain (eliminates decoy/uninitialized ELFs)
            for (int i = 0; i < count; ++i) {
                for (uintptr_t fOff : fOffs) {
                    uint64_t dc = rpm<uint64_t>(pid, cands[i] + fOff);
                    if (!is_valid_ptr(dc)) continue;
                    uint64_t sf1 = rpm<uint64_t>(pid, dc + Offsets::Base::GameFacade_P2);
                    if (is_valid_ptr(sf1)) return cands[i];
                    uint64_t gf = rpm<uint64_t>(pid, dc);
                    if (is_valid_ptr(gf)) {
                        uint64_t sf2 = rpm<uint64_t>(pid, gf + Offsets::Base::GameFacade_P2);
                        if (is_valid_ptr(sf2)) return cands[i];
                    }
                }
            }

            // Pass 2: Early game boot before StaticFields populated
            for (int i = 0; i < count; ++i) {
                for (uintptr_t fOff : fOffs) {
                    uint64_t dc = rpm<uint64_t>(pid, cands[i] + fOff);
                    if (is_valid_ptr(dc)) return cands[i];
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

        // Tier 1: process_vm_readv (zero open fd footprint, matches STORM_MODS/pewpew)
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
