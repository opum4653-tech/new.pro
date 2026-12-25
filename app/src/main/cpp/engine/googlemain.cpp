// ============================================================================
// STANDALONE ROOT MEMORY SERVICE (UID 0 — ISOLATED & HARDENED)
// Runs as Root (UID 0) with locked-down process surface & scrubbed cmdline/env
// ============================================================================
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include "state.hpp"
#include "memory.hpp"
#include "obf.hpp"

static std::atomic<bool> g_serviceRunning{true};

static void signal_handler(int sig) {
    (void)sig;
    g_serviceRunning.store(false, std::memory_order_relaxed);
}

static inline uint64_t steady_ms() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

int main(int argc, char** argv) {
    std::string customShmStr;
    if (argc > 1 && argv[1] && argv[1][0]) {
        customShmStr = argv[1];
    }
    const char* customShm = customShmStr.empty() ? nullptr : customShmStr.c_str();

    // Mask /proc/<pid>/cmdline so package & SHM paths are never exposed
    if (argc > 0 && argv[0]) {
        auto mask = OBF("/system/bin/logd");
        size_t len0 = std::strlen(argv[0]);
        ::sec::wipe(argv[0], len0);
        std::memcpy(argv[0], mask.c_str(), std::min(len0, std::strlen(mask.c_str())));
        for (int i = 1; i < argc; ++i) {
            if (argv[i]) {
                ::sec::wipe(argv[i], std::strlen(argv[i]));
            }
        }
    }

    // Clear inherited su environment (/proc/<pid>/environ) & disable core dumps
    clearenv();
    umask(0077);
    struct rlimit coreLim{0, 0};
    setrlimit(RLIMIT_CORE, &coreLim);

    // Detach session & redirect stdio to /dev/null so parent su returns immediately
    setsid();
    {
        auto devNullPath = OBF("/dev/null");
        int devnull = open(devNullPath.c_str(), O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
    }

    // Block ptrace / /proc/<pid>/{maps,mem,fd} inspection & core dumps
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);

    // Disguise thread name (15 chars fits TASK_COMM_LEN)
    {
        auto tName = OBF("Binder:helper");
        prctl(PR_SET_NAME, tName.c_str(), 0, 0, 0);
    }

    signal(SIGTERM, signal_handler);
    signal(SIGINT, signal_handler);
    signal(SIGHUP, signal_handler);
    signal(SIGPIPE, SIG_IGN);

    SharedHub* hub = get_hub(customShm);
    if (!customShmStr.empty()) {
        ::sec::wipe(&customShmStr[0], customShmStr.size());
    }
    if (!hub) {
        return 1;
    }

    hub->servicePid.store(static_cast<int>(getpid()), std::memory_order_release);
    hub->lastHeartbeat.store(steady_ms(), std::memory_order_release);
    hub->hubMagic.store(kHubMagic, std::memory_order_release);
    hub->serviceAlive.store(true, std::memory_order_release);

    engine_start();

    while (g_serviceRunning.load(std::memory_order_relaxed)) {
        hub->lastHeartbeat.store(steady_ms(), std::memory_order_release);
        hub->serviceAlive.store(true, std::memory_order_release);
        usleep(400000);
    }

    engine_stop();
    wipe_hub(*hub);
    return 0;
}
