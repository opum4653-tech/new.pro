#pragma once
// ============================================================================
// UNIVERSAL ROOT MEMORY CLIENT (ALL ROOT PHONES: Magisk / KernelSU / APatch)
// Uses /proc/<pid>/mem (pread64 / pwrite64) with process_vm_readv / writev fallback
// ============================================================================
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/uio.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <dirent.h>
#include <cstdio>
#include <cstdlib>

#ifndef __NR_process_vm_readv
#if defined(__aarch64__)
#define __NR_process_vm_readv 270
#define __NR_process_vm_writev 271
#elif defined(__arm__)
#define __NR_process_vm_readv 376
#define __NR_process_vm_writev 377
#endif
#endif

class UniversalMemClient {
private:
    int m_memFd = -1;
    int m_attachedPid = -1;
    bool m_useDirectMem = true;

    void closeHandle() {
        if (m_memFd >= 0) {
            close(m_memFd);
            m_memFd = -1;
        }
        m_attachedPid = -1;
    }

    bool ensureAttached(int pid) {
        if (pid <= 0) return false;
        if (pid == m_attachedPid && m_memFd >= 0) return true;

        closeHandle();
        m_attachedPid = pid;

        char path[64];
        snprintf(path, sizeof(path), "/proc/%d/mem", pid);

        // Primary: Open with O_RDWR for both read and write
        m_memFd = open(path, O_RDWR | O_LARGEFILE);
        if (m_memFd >= 0) {
            m_useDirectMem = true;
            return true;
        }

        // Secondary: Read-only fallback if O_RDWR fails
        m_memFd = open(path, O_RDONLY | O_LARGEFILE);
        if (m_memFd >= 0) {
            m_useDirectMem = true;
            return true;
        }

        // If direct open fails, flag to rely on process_vm_readv
        m_useDirectMem = false;
        return true;
    }

public:
    UniversalMemClient() : m_memFd(-1), m_attachedPid(-1), m_useDirectMem(true) {}

    ~UniversalMemClient() {
        closeHandle();
    }

    bool test_connection(bool& rootOut) {
        rootOut = (getuid() == 0);
        // Never call read_mem(getpid(), ...) here so we preserve the attached game m_memFd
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

            int fd = open(cmdPath, O_RDONLY);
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

        char line[512];
        uint64_t elfCands[8]{};
        int elfCount = 0;
        uint64_t firstMatch = 0;
        while (fgets(line, sizeof(line), fp)) {
            if (!strstr(line, modName)) continue;
            unsigned long long start = 0;
            if (sscanf(line, "%llx-", &start) != 1 || start == 0) continue;
            uint64_t addr = static_cast<uint64_t>(start);
            if (firstMatch == 0) firstMatch = addr;
            if (!strstr(line, " r") || !strstr(line, "p ")) continue;
            uint32_t magic = 0;
            if (read_mem(pid, addr, &magic, sizeof(magic)) && magic == 0x464C457F) {
                bool dup = false;
                for (int i = 0; i < elfCount; i++) {
                    if (elfCands[i] == addr) { dup = true; break; }
                }
                if (!dup && elfCount < 8) {
                    elfCands[elfCount++] = addr;
                }
            }
        }
        fclose(fp);

        for (int i = 0; i < elfCount; i++) {
            uint64_t p1 = rpm<uint64_t>(pid, elfCands[i] + 0xAD68E18ULL);
            if (p1 > 0x10000000ULL) return elfCands[i];
            uint64_t p2 = rpm<uint64_t>(pid, elfCands[i] + 0xAD6DC18ULL);
            if (p2 > 0x10000000ULL) return elfCands[i];
        }
        if (elfCount > 0) return elfCands[0];
        return firstMatch;
    }

    bool read_mem(int pid, uint64_t addr, void* buf, size_t size) {
        if (pid <= 0 || addr < 0x10000ULL || !buf || size == 0) return false;
        if (!ensureAttached(pid)) return false;

        // Tier 1: /proc/<pid>/mem direct pread64
        if (m_useDirectMem && m_memFd >= 0) {
            ssize_t n = pread64(m_memFd, buf, size, static_cast<off64_t>(addr));
            if (n == static_cast<ssize_t>(size)) {
                return true;
            }
        }

        // Tier 2: process_vm_readv fallback
        struct iovec localIov { buf, size };
        struct iovec remoteIov { reinterpret_cast<void*>(static_cast<uintptr_t>(addr)), size };
        ssize_t n = syscall(__NR_process_vm_readv, pid, &localIov, 1, &remoteIov, 1, 0);
        return (n == static_cast<ssize_t>(size));
    }

    bool write_mem(int pid, uint64_t addr, const void* buf, size_t size) {
        if (pid <= 0 || addr < 0x10000ULL || !buf || size == 0) return false;
        if (!ensureAttached(pid)) return false;

        // Tier 1: /proc/<pid>/mem direct pwrite64
        if (m_useDirectMem && m_memFd >= 0) {
            ssize_t n = pwrite64(m_memFd, buf, size, static_cast<off64_t>(addr));
            if (n == static_cast<ssize_t>(size)) {
                return true;
            }
        }

        // Tier 2: process_vm_writev fallback
        struct iovec localIov { const_cast<void*>(buf), size };
        struct iovec remoteIov { reinterpret_cast<void*>(static_cast<uintptr_t>(addr)), size };
        ssize_t n = syscall(__NR_process_vm_writev, pid, &localIov, 1, &remoteIov, 1, 0);
        return (n == static_cast<ssize_t>(size));
    }

    template <typename T>
    T rpm(int pid, uint64_t addr) {
        T v{};
        read_mem(pid, addr, &v, sizeof(T));
        return v;
    }
};

// Aliased as KpmClient so existing engine_core.cpp and math.hpp signatures work seamlessly
using KpmClient = UniversalMemClient;
