#pragma once
// ============================================================================
// GOOGLE SYSTEM STATE (MMAP BACKED 4-SLOT LOCK-FREE RING BUFFER)
// Shared across helper.services (root) and libhelper_services.so (app JNI)
// ============================================================================
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <cstring>

static constexpr int kMaxEnemies = 48;
static constexpr int kNumSlots   = 4;

enum DiagCode : uint8_t {
    DIAG_IDLE     = 0,
    DIAG_NO_KPM   = 1,
    DIAG_NO_PID   = 2,
    DIAG_NO_BASE  = 3,
    DIAG_NO_CHAIN = 4,
    DIAG_NO_LP    = 5,
    DIAG_NO_DICT  = 6,
    DIAG_NO_VM    = 7,
    DIAG_OK       = 8
};

#pragma pack(push, 1)
struct EnemyEntry {
    float    headX, headY, headZ;
    float    toeX, toeY, toeZ;
    float    distance;
    int32_t  hp;
    int32_t  maxHp;
    uint8_t  isBot;
    uint8_t  isKnocked;
    uint8_t  isVisible;
    uint8_t  hpValid;
    char     name[32];
    uint64_t addr;
};

struct SharedFrame {
    uint32_t   seq;
    uint8_t    kpmOk;
    uint8_t    physOk;
    uint8_t    inMatch;
    uint8_t    localFiring;
    uint8_t    localSighted;
    uint8_t    diagCode;
    uint16_t   enemyCount;
    int32_t    gamePid;
    uint64_t   il2cppBase;
    uint64_t   baseGame;
    uint64_t   matchPtr;
    uint64_t   localPlayer;
    uint64_t   bestDict;
    float      viewMatrix[16];
    float      camPos[3];
    float      curRot[4];
    uint32_t   loopMs;
    uint64_t   diagDc;
    uint64_t   diagSf;
    uint32_t   gameVariant;
    EnemyEntry enemies[kMaxEnemies];
};
#pragma pack(pop)

static_assert(sizeof(EnemyEntry) == 80, "EnemyEntry must be 80 bytes");
static_assert(offsetof(SharedFrame, enemies) == 172, "SharedFrame header must be 172 bytes");

struct EngineConfig {
    std::atomic<bool>  espActive{false};
    std::atomic<bool>  needHp{false};
    std::atomic<bool>  needKnocked{false};
    std::atomic<bool>  needName{false};

    std::atomic<bool>  aimEnabled{false};
    std::atomic<bool>  aimSafeMode{true};
    std::atomic<float> aimFov{140.0f};
    std::atomic<float> aimSmooth{0.35f};
    std::atomic<int>   aimTrigger{1};
    std::atomic<int>   aimBone{0};
    std::atomic<bool>  aimIgnoreKnocked{true};
    std::atomic<bool>  aimIgnoreBots{false};
    std::atomic<float> aimMaxDist{200.0f};

    std::atomic<int>   screenW{0};
    std::atomic<int>   screenH{0};
};

struct SharedHub {
    SharedFrame           slots[kNumSlots];
    std::atomic<int>      activeSlot{0};
    float                 liveVm[kNumSlots][16];
    std::atomic<int>      activeVmSlot{0};
    EngineConfig          cfg;
    std::atomic<int>      targetPid{-1};
    std::atomic<uint64_t> targetBase{0};
    std::atomic<int>      servicePid{0};
    std::atomic<bool>     serviceAlive{false};
    std::atomic<uint64_t> lastHeartbeat{0};
    std::atomic<float>    espMaxDist{300.0f};
    std::atomic<uint32_t> hubMagic{0};
};

static constexpr uint32_t kHubMagic = 0x4E503032U;

inline SharedHub* get_hub(const char* customShmPath = nullptr) {
    static SharedHub s_fallbackHub{};
    static SharedHub* s_mappedHub = nullptr;
    if (s_mappedHub != nullptr) return s_mappedHub;

    if (!customShmPath || !customShmPath[0]) {
        return &s_fallbackHub;
    }

    int fd = open(customShmPath, O_RDWR | O_CREAT, 0600);
    if (fd < 0) {
        return &s_fallbackHub;
    }

    struct stat st{};
    if (fstat(fd, &st) == 0 && st.st_size < static_cast<off_t>(sizeof(SharedHub))) {
        if (ftruncate(fd, sizeof(SharedHub)) != 0) {
            close(fd);
            return &s_fallbackHub;
        }
    }

    void* ptr = mmap(nullptr, sizeof(SharedHub), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);

    if (ptr == MAP_FAILED || ptr == nullptr) {
        return &s_fallbackHub;
    }

    s_mappedHub = static_cast<SharedHub*>(ptr);
    return s_mappedHub;
}

inline void wipe_hub(SharedHub& hub) {
    hub.serviceAlive.store(false, std::memory_order_release);
    hub.servicePid.store(0, std::memory_order_release);
    hub.lastHeartbeat.store(0, std::memory_order_release);
    hub.hubMagic.store(0, std::memory_order_release);
    hub.targetPid.store(-1, std::memory_order_release);
    hub.targetBase.store(0, std::memory_order_release);
    std::memset(hub.slots, 0, sizeof(hub.slots));
    std::memset(hub.liveVm, 0, sizeof(hub.liveVm));
    hub.activeSlot.store(0, std::memory_order_release);
    hub.activeVmSlot.store(0, std::memory_order_release);
}

#define g_hub (*get_hub())

void engine_start();
void engine_stop();
void engine_set_target(int pid, uint64_t il2cppBase);
void engine_set_callbacks(void* jvm, void* espCallbackObj);
