// ============================================================================
// GOOGLE SERVICE (STANDALONE ROOT ENGINE)
// Package: com.google.android.helper.services
// Runs as Root (UID 0) to Read/Write Target Game Memory Externally
// ============================================================================
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <sys/prctl.h>
#include <chrono>
#include <atomic>
#include "state.hpp"
#include "memory.hpp"

static std::atomic<bool> g_serviceRunning{true};

static void signal_handler(int sig) {
    (void)sig;
    g_serviceRunning.store(false, std::memory_order_relaxed);
}

int main(int argc, char** argv) {
    const char* customShm = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : nullptr;

    // Disguise process name as helper.services (15 chars fits TASK_COMM_LEN)
    prctl(PR_SET_NAME, "helper.services", 0, 0, 0);

    signal(SIGTERM, signal_handler);
    signal(SIGINT, signal_handler);
    signal(SIGHUP, signal_handler);

    SharedHub* hub = get_hub(customShm);
    if (!hub) {
        return 1;
    }

    hub->serviceAlive.store(true, std::memory_order_release);

    engine_start();

    while (g_serviceRunning.load(std::memory_order_relaxed)) {
        uint64_t now = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        hub->lastHeartbeat.store(now, std::memory_order_release);
        hub->serviceAlive.store(true, std::memory_order_release);

        usleep(500000); // 500ms heartbeat
    }

    hub->serviceAlive.store(false, std::memory_order_release);
    engine_stop();
    return 0;
}
