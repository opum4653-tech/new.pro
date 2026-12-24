// ============================================================================
// GOOGLE SERVICE (STANDALONE ROOT ENGINE)
// Package: com.google.android.helper.services
// Runs as Root (UID 0) to Read/Write Target Game Memory Externally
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
#include <unistd.h>
#include "state.hpp"
#include "memory.hpp"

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

    // Mask /proc/<pid>/cmdline so package & SHM paths are not exposed
    if (argc > 0 && argv[0]) {
        static constexpr const char kMaskName[] = "/system/bin/logd";
        size_t len0 = std::strlen(argv[0]);
        std::memset(argv[0], 0, len0);
        std::memcpy(argv[0], kMaskName, std::min(len0, sizeof(kMaskName) - 1));
        for (int i = 1; i < argc; ++i) {
            if (argv[i]) {
                std::memset(argv[i], 0, std::strlen(argv[i]));
            }
        }
    }

    // Detach session & redirect stdio to /dev/null so `su -c` returns immediately
    setsid();
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }

    // Disguise thread name (15 chars fits TASK_COMM_LEN)
    prctl(PR_SET_NAME, "Binder:helper", 0, 0, 0);

    signal(SIGTERM, signal_handler);
    signal(SIGINT, signal_handler);
    signal(SIGHUP, signal_handler);
    signal(SIGPIPE, SIG_IGN);

    SharedHub* hub = get_hub(customShm);
    if (!hub) {
        return 1;
    }

    hub->servicePid.store(static_cast<int>(getpid()), std::memory_order_release);
    hub->lastHeartbeat.store(steady_ms(), std::memory_order_release);
    hub->serviceAlive.store(true, std::memory_order_release);

    engine_start();

    while (g_serviceRunning.load(std::memory_order_relaxed)) {
        hub->lastHeartbeat.store(steady_ms(), std::memory_order_release);
        hub->serviceAlive.store(true, std::memory_order_release);
        usleep(400000); // 400ms heartbeat
    }

    hub->serviceAlive.store(false, std::memory_order_release);
    hub->servicePid.store(0, std::memory_order_release);
    hub->lastHeartbeat.store(0, std::memory_order_release);
    engine_stop();
    return 0;
}
