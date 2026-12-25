// ============================================================================
// GOOGLE HELPER SERVICES C++17 ENGINE CORE (SCRAPER + 300HZ CAMERA + AIMBOT)
// ============================================================================
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstring>
#include <jni.h>
#include <mutex>
#include <string>
#include <sys/prctl.h>
#include <thread>
#include <unordered_map>
#include <unistd.h>

#include "state.hpp"
#include "memory.hpp"
#include "math.hpp"
#include "offsets.hpp"
#include "touchaim_fixed.hpp"

// SharedHub is mapped via get_hub() in state.hpp

static std::atomic<bool>     g_running{false};
static std::thread           g_scraperThread;
static std::thread           g_camThread;

#define g_targetPid  (g_hub.targetPid)
#define g_targetBase (g_hub.targetBase)
static std::atomic<uint64_t> g_cachedCamIntPtr{0};
static std::atomic<bool>     g_inMatchAtomic{false};

static std::mutex            g_cbMutex;
static JavaVM*               g_jvm = nullptr;
static jobject               g_espGlobalRef = nullptr;
static jmethodID             g_postInvalidateMid = nullptr;

static thread_local KpmClient g_kpm;
static VirtualTouchAim       g_touchAim;

static inline uint64_t now_ms() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct JniThreadGuard {
    JNIEnv* env = nullptr;
    bool attached = false;
    JniThreadGuard() {
        std::lock_guard<std::mutex> lk(g_cbMutex);
        if (g_jvm) {
            if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
                if (g_jvm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                    attached = true;
                }
            }
        }
    }
    ~JniThreadGuard() {
        if (attached && g_jvm) {
            g_jvm->DetachCurrentThread();
        }
    }
};

static inline void notify_ui(JNIEnv* env) {
    if (!env) return;
    jobject obj = nullptr;
    jmethodID mid = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_cbMutex);
        obj = g_espGlobalRef;
        mid = g_postInvalidateMid;
        if (obj && mid) {
            env->CallVoidMethod(obj, mid);
            if (env->ExceptionCheck()) env->ExceptionClear();
        }
    }
}

struct PlayerSpan {
    static constexpr uintptr_t kStart = 0x70;
    static constexpr uintptr_t kEnd   = 0x860;
    static constexpr size_t    kSize  = kEnd - kStart;

    uint8_t  buf[kSize]{};
    bool     ok   = false;
    int      pid  = 0;
    uint64_t addr = 0;

    bool load(KpmClient& kpm, int targetPid, uint64_t playerAddr) {
        pid  = targetPid;
        addr = playerAddr;
        ok   = kpm.read_mem(targetPid, playerAddr + kStart, buf, kSize);
        return ok;
    }

    template <typename T>
    T at(uintptr_t offset) const {
        T v{};
        if (ok && offset >= kStart && offset + sizeof(T) <= kEnd) {
            std::memcpy(&v, buf + (offset - kStart), sizeof(T));
            return v;
        }
        if (pid > 0 && addr != 0) {
            return g_kpm.rpm<T>(pid, addr + offset);
        }
        return v;
    }
};

struct BoneCache {
    uint64_t nodePtr  = 0;
    uint64_t matrices = 0;
    uint64_t indices  = 0;
    int32_t  index    = -1;

    bool valid(uint64_t node) const {
        return node == nodePtr && matrices != 0 && indices != 0 && index >= 0;
    }
    void reset() {
        nodePtr = 0; matrices = 0; indices = 0; index = -1;
    }
};

struct EnemyMeta {
    bool        nameLoaded  = false;
    std::string name;
    bool        teamChecked = false;
    bool        isTeammate  = false;
    uint64_t    avatarPtr   = 0;
    uint64_t    uma         = 0;
    uint64_t    hpObj       = 0;
    uint64_t    hpDatas     = 0;
    uint64_t    hpElem0     = 0;
    uint64_t    hpElem1     = 0;
    int32_t     lastHp      = 0;
    int32_t     lastMaxHp   = 0;
    bool        lastHpValid = false;
    bool        lastVisible = false;
    bool        lastKnocked = false;
    uint64_t    lastUmaMs   = 0;
    uint64_t    lastKnkMs   = 0;
    uint64_t    phyX        = 0;
    uint64_t    shadowState = 0;
    uint64_t    headFailUntilMs = 0;
    BoneCache   headBone;
    BoneCache   footBone;
};

struct DictEntry {
    int32_t  hashCode;
    int32_t  next;
    uint64_t key;
    uint64_t value;
};
static_assert(sizeof(DictEntry) == Offsets::Dict::EntryStride, "DictEntry stride mismatch");

static bool get_node_pos_uncached(int pid, uint64_t nodePtr, Vec3& out) {
    if (!is_valid_ptr(nodePtr)) return false;
    uint64_t tfPtr = g_kpm.rpm<uint64_t>(pid, nodePtr + 0x10);
    if (!is_valid_ptr(tfPtr)) return false;
    uint64_t internal = g_kpm.rpm<uint64_t>(pid, tfPtr + 0x10);
    if (!is_valid_ptr(internal)) return false;
    uint64_t hierarchy = g_kpm.rpm<uint64_t>(pid, internal + 0x38);
    if (!is_valid_ptr(hierarchy)) return false;
    int32_t index = g_kpm.rpm<int32_t>(pid, internal + 0x40);
    if (index < 0 || index > 20000) return false;
    uint64_t matrices = g_kpm.rpm<uint64_t>(pid, hierarchy + 0x18);
    uint64_t indices  = g_kpm.rpm<uint64_t>(pid, hierarchy + 0x20);
    return eval_unity_transform(g_kpm, pid, matrices, indices, index, out);
}

static bool get_node_pos_cached(int pid, uint64_t nodePtr, BoneCache& bc, Vec3& out) {
    if (!is_valid_ptr(nodePtr)) return false;
    if (bc.valid(nodePtr)) {
        if (eval_unity_transform(g_kpm, pid, bc.matrices, bc.indices, bc.index, out)) {
            return true;
        }
        bc.reset();
    }
    uint64_t tfPtr = g_kpm.rpm<uint64_t>(pid, nodePtr + 0x10);
    if (!is_valid_ptr(tfPtr)) return false;
    uint64_t internal = g_kpm.rpm<uint64_t>(pid, tfPtr + 0x10);
    if (!is_valid_ptr(internal)) return false;
    uint64_t hierarchy = g_kpm.rpm<uint64_t>(pid, internal + 0x38);
    if (!is_valid_ptr(hierarchy)) return false;
    int32_t index = g_kpm.rpm<int32_t>(pid, internal + 0x40);
    if (index < 0 || index > 20000) return false;
    uint64_t matrices = g_kpm.rpm<uint64_t>(pid, hierarchy + 0x18);
    uint64_t indices  = g_kpm.rpm<uint64_t>(pid, hierarchy + 0x20);
    if (!is_valid_ptr(matrices) || !is_valid_ptr(indices)) return false;

    bc.nodePtr  = nodePtr;
    bc.matrices = matrices;
    bc.indices  = indices;
    bc.index    = index;
    return eval_unity_transform(g_kpm, pid, matrices, indices, index, out);
}

static bool read_health_cached(int pid, const PlayerSpan& span, const Offsets::OffsetProfile& prof,
                               EnemyMeta& meta, int32_t& curHP, int32_t& maxHP) {
    uint64_t hpObj = span.at<uint64_t>(prof.playerHP);
    if (!is_valid_ptr(hpObj)) return false;
    if (hpObj != meta.hpObj || !is_valid_ptr(meta.hpDatas) || !is_valid_ptr(meta.hpElem0)) {
        meta.hpObj   = hpObj;
        meta.hpDatas = g_kpm.rpm<uint64_t>(pid, hpObj + Offsets::HP::List);
        if (!is_valid_ptr(meta.hpDatas)) return false;
        meta.hpElem0 = g_kpm.rpm<uint64_t>(pid, meta.hpDatas + Offsets::HP::Entry);
        meta.hpElem1 = g_kpm.rpm<uint64_t>(pid, meta.hpDatas + 0x28);
    }
    if (!is_valid_ptr(meta.hpElem0)) return false;
    uint32_t rawCur = g_kpm.rpm<uint32_t>(pid, meta.hpElem0 + Offsets::HP::Value);
    curHP = static_cast<int32_t>(rawCur <= 10000U ? rawCur : (rawCur & 0xFFFFU));
    maxHP = 200;
    bool maxRead = false;
    if (is_valid_ptr(meta.hpElem1)) {
        uint32_t rawMax = g_kpm.rpm<uint32_t>(pid, meta.hpElem1 + Offsets::HP::Value);
        int32_t m = static_cast<int32_t>(rawMax <= 10000U ? rawMax : (rawMax & 0xFFFFU));
        if (m >= 1 && m <= 1000) { maxHP = m; maxRead = true; }
    }
    if (maxHP < curHP) maxHP = curHP;
    if (maxHP <= 0) maxHP = (curHP > 0) ? curHP : 200;
    return curHP >= 0 && curHP <= 10000 && (curHP > 0 || maxRead);
}

static bool read_il2cpp_ascii(int pid, uint64_t sp, char out[32]) {
    out[0] = '\0';
    if (!is_valid_ptr(sp)) return false;
    int32_t len = g_kpm.rpm<int32_t>(pid, sp + 0x10);
    if (len <= 0 || len > 64) return false;
    uint16_t utf16[65]{};
    if (!g_kpm.read_mem(pid, sp + 0x14, utf16, static_cast<size_t>(len) * 2)) return false;
    int n = 0;
    for (int i = 0; i < len && n < 31; ++i) {
        uint16_t c = utf16[i];
        if (c >= 0x20 && c <= 0x7E) out[n++] = static_cast<char>(c);
    }
    out[n] = '\0';
    return n > 0;
}

static void read_name(int pid, const PlayerSpan& span, const Offsets::OffsetProfile& prof, char out[32]) {
    out[0] = '\0';
    if (prof.playerName != 0) {
        if (read_il2cpp_ascii(pid, span.at<uint64_t>(prof.playerName), out)) return;
    }
    if (prof.playerNameAlt != 0) {
        read_il2cpp_ascii(pid, span.at<uint64_t>(prof.playerNameAlt), out);
    }
}

struct ChainInfo {
    uint64_t bg    = 0;
    uint64_t match = 0;
    uint64_t lp    = 0;
    uint64_t dict  = 0;
    uint64_t dc    = 0;
    uint64_t sf    = 0;
};

static ChainInfo resolve_chain(int pid, uint64_t base, const Offsets::OffsetProfile& prof, uint64_t& cachedDynFacadeOff) {
    ChainInfo best{};
    int bestScore = -1;
    uint64_t lastDc = 0, lastSf = 0, lastBg = 0;

    uintptr_t facadeOffs[2] = { prof.gameFacade, prof.gameFacadeAlt };
    if (prof.facadeMethodRvas[0] != 0) {
        if (cachedDynFacadeOff == 0) {
            cachedDynFacadeOff = g_kpm.resolve_facade_dynamic(pid, base, prof, true);
            if (cachedDynFacadeOff == 0) {
                cachedDynFacadeOff = g_kpm.resolve_facade_dynamic(pid, base, prof, false);
            }
        }
        facadeOffs[0] = static_cast<uintptr_t>(cachedDynFacadeOff);
        facadeOffs[1] = 0;
    }

    const uintptr_t staticOffs[2] = { 0x0, 0x8 };
    DictEntry sampleBlock[24];

    for (uintptr_t fOff : facadeOffs) {
        if (fOff == 0) continue;
        uint64_t directCell = g_kpm.rpm<uint64_t>(pid, base + fOff);
        if (!is_valid_ptr(directCell)) continue;
        if (!lastDc) lastDc = directCell;
        uint64_t cands[2] = { directCell, g_kpm.rpm<uint64_t>(pid, directCell) };

        for (uint64_t gfClass : cands) {
            if (!is_valid_ptr(gfClass)) continue;
            uint64_t staticFields = g_kpm.rpm<uint64_t>(pid, gfClass + prof.gameFacadeP2);
            if (!is_valid_ptr(staticFields)) continue;
            if (!lastSf) lastSf = staticFields;

            for (uintptr_t sOff : staticOffs) {
                uint64_t bg = g_kpm.rpm<uint64_t>(pid, staticFields + sOff);
                if (!is_valid_ptr(bg)) continue;
                if (!lastBg) lastBg = bg;
                uint64_t match = g_kpm.rpm<uint64_t>(pid, bg + prof.baseGameMatch);
                if (!is_valid_ptr(match)) continue;

                uint64_t lp = g_kpm.rpm<uint64_t>(pid, match + prof.matchLocalPlayer);
                int score = is_valid_ptr(lp) ? 1000 : 0;

                uint64_t dicts[4] = {
                    g_kpm.rpm<uint64_t>(pid, bg + prof.matchPlayerDict),
                    g_kpm.rpm<uint64_t>(pid, bg + 0xC8),
                    g_kpm.rpm<uint64_t>(pid, match + prof.matchPlayerDict),
                    g_kpm.rpm<uint64_t>(pid, match + 0xC8)
                };
                uint64_t bestDict = 0;
                int bestDictScore = -1;
                for (uint64_t d : dicts) {
                    if (!is_valid_ptr(d)) continue;
                    uint64_t ent = g_kpm.rpm<uint64_t>(pid, d + Offsets::Dict::Entries);
                    int32_t cnt  = g_kpm.rpm<int32_t>(pid, d + Offsets::Dict::Count);
                    if (!is_valid_ptr(ent) || cnt < 0 || cnt > 500) continue;
                    int usable = 0;
                    int attempts = 0;
                    for (int baseI = 0; baseI < cnt && usable < 8 && attempts < 24; baseI += 24) {
                        int sampleN = std::min(cnt - baseI, 24);
                        if (!g_kpm.read_mem(pid, ent + Offsets::Dict::ArrayHeader + static_cast<uint64_t>(baseI) * sizeof(DictEntry),
                                            sampleBlock, static_cast<size_t>(sampleN) * sizeof(DictEntry))) {
                            continue;
                        }
                        for (int si = 0; si < sampleN && usable < 8 && attempts < 24; ++si) {
                            uint64_t ep = sampleBlock[si].value;
                            if (!is_valid_ptr(ep) || untag_ptr(ep) < 0x10000000ULL || same_ptr(ep, lp)) continue;
                            attempts++;
                            if (g_kpm.rpm<uint8_t>(pid, ep + prof.playerIsDead) != 0) continue;
                            if (is_valid_ptr(g_kpm.rpm<uint64_t>(pid, ep + prof.playerHeadTF))) {
                                usable++;
                            }
                        }
                    }
                    int dScore = usable * 100 + std::min(cnt, 50);
                    if (dScore > bestDictScore) {
                        bestDictScore = dScore;
                        bestDict = d;
                    }
                }
                if (bestDictScore > 0) score += bestDictScore;

                int32_t ms = g_kpm.rpm<int32_t>(pid, match + prof.matchIsRunning);
                if (ms == 1 || (ms != 0 && ms != 4)) score += 50;

                if (score > bestScore) {
                    bestScore = score;
                    best = { bg, match, lp, bestDict, directCell, staticFields };
                }
            }
        }
    }
    if (bestScore < 0) {
        best.dc = lastDc;
        best.sf = lastSf;
        best.bg = lastBg;
        if (prof.facadeMethodRvas[0] != 0 && !is_valid_ptr(lastBg)) {
            cachedDynFacadeOff = 0;
        }
    }
    return best;
}

static bool try_matrix(int pid, uint64_t intPtr, float outM[16]) {
    if (!is_valid_ptr(intPtr)) return false;
    float m[16]{};
    if (!g_kpm.read_mem(pid, intPtr + Offsets::Camera::Matrix, m, sizeof(m))) return false;
    if (!is_valid_matrix(m)) return false;
    std::memcpy(outM, m, sizeof(m));
    return true;
}

static bool resolve_view_matrix(int pid, uint64_t bg, uint64_t lp, const Offsets::OffsetProfile& prof, float outM[16]) {
    uint64_t cachedInt = g_cachedCamIntPtr.load(std::memory_order_relaxed);
    if (is_valid_ptr(cachedInt) && try_matrix(pid, cachedInt, outM)) return true;

    uint64_t camObj = g_kpm.rpm<uint64_t>(pid, lp + prof.playerCamera);
    if (is_valid_ptr(camObj)) {
        const uintptr_t follows[3] = { prof.cameraFollow, prof.cameraFollowAlt, 0x28 };
        for (uintptr_t fOff : follows) {
            if (fOff == 0) continue;
            uint64_t camPtr = g_kpm.rpm<uint64_t>(pid, camObj + fOff);
            if (!is_valid_ptr(camPtr)) continue;
            uint64_t intPtr = g_kpm.rpm<uint64_t>(pid, camPtr + Offsets::Camera::IntPtr);
            if (try_matrix(pid, intPtr, outM)) {
                g_cachedCamIntPtr.store(intPtr, std::memory_order_relaxed);
                return true;
            }
        }
    }

    uint64_t camMgr = g_kpm.rpm<uint64_t>(pid, bg + prof.cameraBase);
    if (is_valid_ptr(camMgr)) {
        const uintptr_t camOffs[2] = { 0x20, 0x28 };
        for (uintptr_t cOff : camOffs) {
            uint64_t c = g_kpm.rpm<uint64_t>(pid, camMgr + cOff);
            if (is_valid_ptr(c)) {
                uint64_t intPtr = g_kpm.rpm<uint64_t>(pid, c + Offsets::Camera::IntPtr);
                if (try_matrix(pid, intPtr, outM)) {
                    g_cachedCamIntPtr.store(intPtr, std::memory_order_relaxed);
                    return true;
                }
            }
        }
    }
    return false;
}

static void run_native_aim(int pid, const Offsets::OffsetProfile& prof, SharedFrame& f, uint64_t& lockedAddr) {
    if (!g_hub.cfg.aimEnabled.load(std::memory_order_relaxed) || !f.inMatch || f.enemyCount == 0) {
        lockedAddr = 0;
        g_touchAim.release();
        return;
    }

    int trig = g_hub.cfg.aimTrigger.load(std::memory_order_relaxed);
    bool active = (trig == 0) ||
                  (trig == 1 && f.localFiring) ||
                  (trig == 2 && f.localSighted) ||
                  (trig >= 3 && (f.localFiring || f.localSighted));
    if (!active) {
        lockedAddr = 0;
        g_touchAim.release();
        return;
    }

    int sw = g_hub.cfg.screenW.load(std::memory_order_relaxed);
    int sh = g_hub.cfg.screenH.load(std::memory_order_relaxed);
    if (sw <= 0 || sh <= 0) {
        g_touchAim.release();
        return;
    }

    float cx = sw * 0.5f, cy = sh * 0.5f;
    float maxFov = g_hub.cfg.aimFov.load(std::memory_order_relaxed);
    float maxDist = g_hub.cfg.aimMaxDist.load(std::memory_order_relaxed);
    bool ignoreKnk = g_hub.cfg.aimIgnoreKnocked.load(std::memory_order_relaxed);
    bool ignoreBot = g_hub.cfg.aimIgnoreBots.load(std::memory_order_relaxed);

    auto is_cand = [&](const EnemyEntry& e) -> bool {
        if (!e.isVisible) return false;
        if (e.distance > maxDist || (e.hpValid && e.hp <= 0)) return false;
        if (ignoreKnk && e.isKnocked) return false;
        if (ignoreBot && e.isBot) return false;
        return true;
    };

    auto screen_dist = [&](const EnemyEntry& e) -> float {
        float sx, sy;
        if (!world_to_screen(f.viewMatrix, e.headX, e.headY, e.headZ, sw, sh, sx, sy)) return 1e9f;
        if (sx < 0.0f || sx > static_cast<float>(sw) || sy < 0.0f || sy > static_cast<float>(sh)) return 1e9f;
        float dx = sx - cx, dy = sy - cy;
        return std::sqrt(dx * dx + dy * dy);
    };

    const EnemyEntry* chosen = nullptr;
    if (lockedAddr != 0) {
        for (int i = 0; i < f.enemyCount; ++i) {
            if (same_ptr(f.enemies[i].addr, lockedAddr)) {
                if (is_cand(f.enemies[i]) && screen_dist(f.enemies[i]) <= maxFov * 1.6f) {
                    chosen = &f.enemies[i];
                }
                break;
            }
        }
    }
    if (!chosen) {
        float bestSd = maxFov;
        for (int i = 0; i < f.enemyCount; ++i) {
            if (!is_cand(f.enemies[i])) continue;
            float sd = screen_dist(f.enemies[i]);
            if (sd < bestSd) {
                bestSd = sd;
                chosen = &f.enemies[i];
            }
        }
    }

    if (!chosen) {
        lockedAddr = 0;
        g_touchAim.release();
        return;
    }
    lockedAddr = chosen->addr;

    int bone = g_hub.cfg.aimBone.load(std::memory_order_relaxed);
    float frac = (bone == 0) ? 1.0f : (bone == 1 ? 0.86f : 0.68f);
    // Subtle organic bone micro-drift prevents robotic pixel-identical shot locking
    double tSec = static_cast<double>(now_ms()) * 0.0031;
    float jitterFrac = static_cast<float>(std::sin(tSec)) * 0.012f;
    float effFrac = std::clamp(frac + jitterFrac, 0.62f, 1.0f);
    float tx = chosen->toeX + (chosen->headX - chosen->toeX) * effFrac;
    float ty = chosen->toeY + (chosen->headY - chosen->toeY) * effFrac;
    float tz = chosen->toeZ + (chosen->headZ - chosen->toeZ) * effFrac;

    float smooth = std::clamp(g_hub.cfg.aimSmooth.load(std::memory_order_relaxed), 0.05f, 1.0f);
    if (g_hub.cfg.aimSafeMode.load(std::memory_order_relaxed)) {
        if (!g_touchAim.init(sw, sh)) return;
        float sens = f.localSighted ? 0.68f : 1.0f;
        g_touchAim.setSensitivity(sens, sens);
        static uint64_t lastTouchMs = 0;
        uint64_t tNow = now_ms();
        if (tNow - lastTouchMs < 10) return;

        float sx = 0.0f, sy = 0.0f;
        if (!world_to_screen(f.viewMatrix, tx, ty, tz, sw, sh, sx, sy)) {
            g_touchAim.release();
            return;
        }
        float dx = sx - cx;
        float dy = sy - cy;
        float distPx = std::sqrt(dx * dx + dy * dy);
        if (distPx < 2.5f) {
            g_touchAim.tick();
            return; // Inside deadzone: hold steady on target head
        }
        float gain = std::clamp(0.18f + smooth * 0.58f, 0.15f, 0.85f);
        float maxStep = std::max(80.0f, static_cast<float>(sw) * 0.08f);
        float stepX = std::clamp(dx * gain, -maxStep, maxStep);
        float stepY = std::clamp(dy * gain, -maxStep, maxStep);
        g_touchAim.move_delta(stepX, stepY);
        lastTouchMs = tNow;
    } else {
        g_touchAim.release();
        bool writeActive = f.localFiring || (trig == 2 && f.localSighted);
        if (!writeActive) return; // Event-based: only write while firing (or scoping if Scope trigger)
        static uint64_t lastWriteMs = 0;
        uint64_t tNow = now_ms();
        if (tNow - lastWriteMs < 16) return; // ~60Hz human cadence
        lastWriteMs = tNow;

        // Smooth human-clamped Player_Rotation (matches camera/bullet direction to avoid trajectory desync kicks)
        float targetQ[4], nextQ[4];
        if (!look_rotation(tx - f.camPos[0], ty - f.camPos[1], tz - f.camPos[2], targetQ)) return;
        float curNorm = std::sqrt(
            f.curRot[0] * f.curRot[0] + f.curRot[1] * f.curRot[1] +
            f.curRot[2] * f.curRot[2] + f.curRot[3] * f.curRot[3]);
        if (curNorm < 0.9f || curNorm > 1.1f) return;
        float qDot = std::fabs(
            (f.curRot[0] * targetQ[0] + f.curRot[1] * targetQ[1] +
             f.curRot[2] * targetQ[2] + f.curRot[3] * targetQ[3]) / curNorm);
        // Hard 25-degree angular cone cap (cos(25/2 deg) ~= 0.976) + deadband < 0.25 deg
        if (qDot < 0.976f || qDot > 0.99999f) return;
        float maxStepRad = std::clamp(0.03f + smooth * 0.055f, 0.025f, 0.085f);
        if (slerp_clamped(f.curRot, targetQ, smooth * 0.65f, maxStepRad, nextQ)) {
            uint64_t rotAddr = untag_ptr(f.localPlayer + prof.playerRotation);
            mem_guard::Scope writeGuard(rotAddr, sizeof(nextQ));
            g_kpm.write_mem(pid, rotAddr, nextQ, sizeof(nextQ));
        }
        wipe_mem(targetQ, sizeof(targetQ));
        wipe_mem(nextQ, sizeof(nextQ));
        wipe_mem(f.curRot, sizeof(f.curRot));
    }
}

static void cam_loop() {
    {
        auto tName = OBF("Binder:1204_1");
        prctl(PR_SET_NAME, tName.c_str(), 0, 0, 0);
    }
    JniThreadGuard jni;

    while (g_running.load(std::memory_order_relaxed)) {
        int pid = g_targetPid.load(std::memory_order_relaxed);
        uint64_t intPtr = g_cachedCamIntPtr.load(std::memory_order_relaxed);
        if (g_inMatchAtomic.load(std::memory_order_relaxed) && pid > 0 && is_valid_ptr(intPtr)) {
            int nextVm = (g_hub.activeVmSlot.load(std::memory_order_relaxed) + 1) % kNumSlots;
            if (try_matrix(pid, intPtr, g_hub.liveVm[nextVm])) {
                g_hub.activeVmSlot.store(nextVm, std::memory_order_release);
                notify_ui(jni.env);
            }
            usleep(6000);
        } else {
            usleep(25000);
        }
    }
}

static void scraper_loop() {
    {
        auto tName = OBF("Binder:1204_2");
        prctl(PR_SET_NAME, tName.c_str(), 0, 0, 0);
    }
    JniThreadGuard jni;

    std::unordered_map<uint64_t, EnemyMeta> metaCache;
    metaCache.reserve(64);

    ChainInfo cachedChain{};
    int lastPidSeen = -1;
    uint64_t lastBaseSeen = 0;
    GameVariant curVariant = VARIANT_NONE;
    GameVariant lastVariantSeen = VARIANT_NONE;
    uint64_t dynFacadeOff = 0;
    uint64_t lastChainMs = 0;
    uint64_t lastIdleMs = 0;
    uint64_t lastPidScanMs = 0;
    uint64_t lastBaseScanMs = 0;
    uint64_t lastPidAliveMs = 0;
    uint64_t lastBaseVerifyMs = 0;
    uint64_t lockedAimAddr = 0;
    uint32_t seqCounter = 0;

    auto publish = [&](SharedFrame& frame, uint8_t diag) {
        if (diag != DIAG_OK) g_touchAim.release();
        frame.seq = ++seqCounter;
        frame.diagCode = diag;
        int nextSlot = (g_hub.activeSlot.load(std::memory_order_relaxed) + 1) % kNumSlots;
        std::memcpy(&g_hub.slots[nextSlot], &frame,
                    offsetof(SharedFrame, enemies) + static_cast<size_t>(frame.enemyCount) * sizeof(EnemyEntry));
        g_hub.activeSlot.store(nextSlot, std::memory_order_release);
        notify_ui(jni.env);
    };

    SharedFrame work{};

    while (g_running.load(std::memory_order_relaxed)) {
        uint64_t t0 = now_ms();
        bool aimOn   = g_hub.cfg.aimEnabled.load(std::memory_order_relaxed);
        bool aimSafe = g_hub.cfg.aimSafeMode.load(std::memory_order_relaxed);
        bool anyFeature = g_hub.cfg.espActive.load(std::memory_order_relaxed) || aimOn;

        // Pre-warm uinput touch device in lobby when Touch Aim is active so InputManager
        // never sees a sudden touchscreen hotplug mid-match; destroy when disabled.
        if (aimOn && aimSafe) {
            int swPre = g_hub.cfg.screenW.load(std::memory_order_relaxed);
            int shPre = g_hub.cfg.screenH.load(std::memory_order_relaxed);
            if (swPre > 0 && shPre > 0) {
                g_touchAim.init(swPre, shPre);
            }
        } else if (g_touchAim.valid()) {
            g_touchAim.destroy();
        }

        int pid = g_targetPid.load(std::memory_order_relaxed);
        uint64_t base = g_targetBase.load(std::memory_order_relaxed);

        if (pid > 0 && (curVariant == VARIANT_NONE || pid != lastPidSeen || (t0 - lastPidAliveMs >= 1500))) {
            lastPidAliveMs = t0;
            GameVariant checked = (kill(pid, 0) == 0) ? g_kpm.verify_pid_variant(pid) : VARIANT_NONE;
            if (checked == VARIANT_NONE) {
                pid = -1;
                base = 0;
                curVariant = VARIANT_NONE;
                g_targetPid.store(-1, std::memory_order_relaxed);
                g_targetBase.store(0, std::memory_order_relaxed);
            } else {
                curVariant = checked;
            }
        }
        if (pid <= 0) {
            curVariant = VARIANT_NONE;
            if (t0 - lastPidScanMs >= 1000) {
                lastPidScanMs = t0;
                pid = g_kpm.detect_game_pid(curVariant);
                if (pid > 0 && curVariant != VARIANT_NONE) {
                    g_targetPid.store(pid, std::memory_order_relaxed);
                } else {
                    pid = -1;
                    curVariant = VARIANT_NONE;
                }
            }
        }

        const Offsets::OffsetProfile* prof = Offsets::profile_for_variant(curVariant);

        if (pid > 0 && prof && base == 0 && (t0 - lastBaseScanMs >= 1000)) {
            lastBaseScanMs = t0;
            auto libName = OBF("libil2cpp.so");
            base = g_kpm.get_module_base(pid, libName.c_str(), prof);
            if (base > 0) g_targetBase.store(base, std::memory_order_relaxed);
        }

        if (pid != lastPidSeen || base != lastBaseSeen || curVariant != lastVariantSeen) {
            lastPidSeen = pid;
            lastBaseSeen = base;
            lastVariantSeen = curVariant;
            cachedChain = {};
            dynFacadeOff = 0;
            g_cachedCamIntPtr.store(0, std::memory_order_relaxed);
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            metaCache.clear();
            lockedAimAddr = 0;
        }

        if (!anyFeature) {
            g_touchAim.release();
            if (!metaCache.empty()) metaCache.clear();
            cachedChain = {};
            if (t0 - lastIdleMs >= 500) {
                lastIdleMs = t0;
                std::memset(&work, 0, offsetof(SharedFrame, enemies));
                bool phys = false;
                bool kpmOk = g_kpm.test_connection(phys);
                work.kpmOk = kpmOk ? 1 : 0;
                work.physOk = phys ? 1 : 0;
                work.gamePid = pid;
                work.il2cppBase = base;
                work.gameVariant = static_cast<uint32_t>(curVariant);
                g_inMatchAtomic.store(false, std::memory_order_relaxed);
                publish(work, DIAG_IDLE);
            }
            usleep(50000);
            continue;
        }

        std::memset(&work, 0, offsetof(SharedFrame, enemies));
        bool phys = false;
        bool kpmOk = g_kpm.test_connection(phys);
        work.kpmOk = kpmOk ? 1 : 0;
        work.physOk = phys ? 1 : 0;
        work.gamePid = pid;
        work.il2cppBase = base;
        work.gameVariant = static_cast<uint32_t>(curVariant);

        if (!kpmOk) {
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            publish(work, DIAG_NO_KPM);
            usleep(100000);
            continue;
        }
        if (pid <= 0 || !prof) {
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            publish(work, DIAG_NO_PID);
            usleep(100000);
            continue;
        }
        if (base == 0) {
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            publish(work, DIAG_NO_BASE);
            usleep(100000);
            continue;
        }

        bool needChain = !is_valid_ptr(cachedChain.bg) || !is_valid_ptr(cachedChain.match) ||
                         !is_valid_ptr(cachedChain.lp) || !is_valid_ptr(cachedChain.dict) ||
                         (t0 - lastChainMs >= 1200);
        if (needChain) {
            lastChainMs = t0;
            ChainInfo c = resolve_chain(pid, base, *prof, dynFacadeOff);
            if (!same_ptr(c.match, cachedChain.match) || !same_ptr(c.lp, cachedChain.lp) || !same_ptr(c.dict, cachedChain.dict)) {
                metaCache.clear();
                g_cachedCamIntPtr.store(0, std::memory_order_relaxed);
            }
            cachedChain = c;
        }

        work.baseGame = cachedChain.bg;
        work.matchPtr = cachedChain.match;
        work.localPlayer = cachedChain.lp;
        work.bestDict = cachedChain.dict;
        work.diagDc = cachedChain.dc;
        work.diagSf = cachedChain.sf;

        if (!is_valid_ptr(cachedChain.bg) || !is_valid_ptr(cachedChain.match)) {
            if (t0 - lastBaseVerifyMs >= 1500) {
                lastBaseVerifyMs = t0;
                auto libName = OBF("libil2cpp.so");
                uint64_t freshBase = g_kpm.get_module_base(pid, libName.c_str(), prof);
                if (freshBase > 0 && freshBase != base) {
                    g_targetBase.store(freshBase, std::memory_order_relaxed);
                }
            }
            cachedChain = {};
            g_cachedCamIntPtr.store(0, std::memory_order_relaxed);
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            publish(work, DIAG_NO_CHAIN);
            usleep(50000);
            continue;
        }

        int32_t msMatch = g_kpm.rpm<int32_t>(pid, cachedChain.match + prof->matchIsRunning);
        int32_t msBase  = g_kpm.rpm<int32_t>(pid, cachedChain.bg + prof->matchIsRunning);
        bool matchActive = is_valid_ptr(cachedChain.lp) || (msMatch == 1 || (msMatch != 4 && msMatch != 0)) || (msBase == 1);
        if (!matchActive || !is_valid_ptr(cachedChain.lp) || !is_valid_ptr(cachedChain.dict)) {
            uint8_t d = !is_valid_ptr(cachedChain.lp) ? DIAG_NO_LP : (!is_valid_ptr(cachedChain.dict) ? DIAG_NO_DICT : DIAG_IDLE);
            cachedChain = {};
            g_cachedCamIntPtr.store(0, std::memory_order_relaxed);
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            publish(work, d);
            usleep(50000);
            continue;
        }

        if (!resolve_view_matrix(pid, cachedChain.bg, cachedChain.lp, *prof, work.viewMatrix)) {
            g_cachedCamIntPtr.store(0, std::memory_order_relaxed);
            g_inMatchAtomic.store(false, std::memory_order_relaxed);
            publish(work, DIAG_NO_VM);
            usleep(20000);
            continue;
        }

        work.inMatch = 1;
        g_inMatchAtomic.store(true, std::memory_order_relaxed);

        if (g_hub.cfg.aimEnabled.load(std::memory_order_relaxed)) {
            work.localFiring = g_kpm.rpm<uint8_t>(pid, cachedChain.lp + prof->playerIsFiring) ? 1 : 0;
            uint64_t wPtr = g_kpm.rpm<uint64_t>(pid, cachedChain.lp + prof->playerWeapon);
            work.localSighted = (is_valid_ptr(wPtr) && g_kpm.rpm<uint8_t>(pid, wPtr + prof->weaponIsSight) != 0) ? 1 : 0;
            g_kpm.read_mem(pid, cachedChain.lp + prof->playerRotation, work.curRot, sizeof(work.curRot));
        }

        Vec3 camPos{};
        if (!get_camera_position(work.viewMatrix, camPos)) {
            uint64_t localHead = g_kpm.rpm<uint64_t>(pid, cachedChain.lp + prof->playerHeadTF);
            get_node_pos_uncached(pid, localHead, camPos);
        }
        work.camPos[0] = camPos.x; work.camPos[1] = camPos.y; work.camPos[2] = camPos.z;

        uint64_t entriesArr = g_kpm.rpm<uint64_t>(pid, cachedChain.dict + Offsets::Dict::Entries);
        int32_t  entryCount = g_kpm.rpm<int32_t>(pid, cachedChain.dict + Offsets::Dict::Count);
        if (!is_valid_ptr(entriesArr) || entryCount <= 0) {
            lastChainMs = 0;
            work.loopMs = static_cast<uint32_t>(now_ms() - t0);
            publish(work, DIAG_OK);
            usleep(10000);
            continue;
        }
        if (entryCount > 128) entryCount = 128;

        bool needKnk = g_hub.cfg.needKnocked.load(std::memory_order_relaxed) || g_hub.cfg.aimEnabled.load(std::memory_order_relaxed);
        bool needName = g_hub.cfg.needName.load(std::memory_order_relaxed);
        bool espOn = g_hub.cfg.espActive.load(std::memory_order_relaxed);
        bool aimCfgOn = g_hub.cfg.aimEnabled.load(std::memory_order_relaxed);
        float maxRenderDist = 600.0f;
        if (espOn && aimCfgOn) {
            maxRenderDist = std::max(g_hub.espMaxDist.load(std::memory_order_relaxed),
                                     g_hub.cfg.aimMaxDist.load(std::memory_order_relaxed));
        } else if (espOn) {
            maxRenderDist = g_hub.espMaxDist.load(std::memory_order_relaxed);
        } else if (aimCfgOn) {
            maxRenderDist = g_hub.cfg.aimMaxDist.load(std::memory_order_relaxed);
        }
        maxRenderDist = std::clamp(maxRenderDist, 10.0f, 600.0f);
        int sw = g_hub.cfg.screenW.load(std::memory_order_relaxed);
        int sh = g_hub.cfg.screenH.load(std::memory_order_relaxed);

        DictEntry block[64];
        uint16_t outCount = 0;

        for (int baseIdx = 0; baseIdx < entryCount && outCount < kMaxEnemies; baseIdx += 64) {
            int batch = std::min(64, entryCount - baseIdx);
            uint64_t blkAddr = entriesArr + Offsets::Dict::ArrayHeader + static_cast<uint64_t>(baseIdx) * sizeof(DictEntry);
            if (!g_kpm.read_mem(pid, blkAddr, block, static_cast<size_t>(batch) * sizeof(DictEntry))) continue;

            for (int i = 0; i < batch && outCount < kMaxEnemies; ++i) {
                uint64_t pAddr = block[i].value;
                if (!is_valid_ptr(pAddr) || untag_ptr(pAddr) < 0x10000000ULL || same_ptr(pAddr, cachedChain.lp)) continue;

                PlayerSpan span;
                span.load(g_kpm, pid, pAddr);
                if (span.at<uint8_t>(prof->playerIsDead) != 0) continue;

                uint64_t av = span.at<uint64_t>(prof->playerAvatar);
                if (!is_valid_ptr(av)) continue;

                uint64_t metaKey = untag_ptr(pAddr);
                EnemyMeta& meta = metaCache[metaKey];
                if (!same_ptr(meta.avatarPtr, av)) {
                    meta.avatarPtr   = av;
                    meta.uma         = 0;
                    meta.teamChecked = false;
                    meta.isTeammate  = false;
                    meta.nameLoaded  = false;
                    meta.name.clear();
                    meta.hpObj       = 0;
                    meta.hpDatas     = 0;
                    meta.hpElem0     = 0;
                    meta.hpElem1     = 0;
                    meta.lastHpValid = false;
                    meta.lastVisible = false;
                    meta.lastUmaMs   = 0;
                    meta.lastKnkMs   = 0;
                    meta.phyX        = 0;
                    meta.shadowState = 0;
                    meta.headBone.reset();
                    meta.footBone.reset();
                }

                if (!is_valid_ptr(meta.uma) || meta.lastUmaMs == 0 || (t0 - meta.lastUmaMs >= 50)) {
                    meta.lastUmaMs = t0;
                    uint64_t uma = g_kpm.rpm<uint64_t>(pid, av + prof->avatarUma);
                    if (!is_valid_ptr(uma)) {
                        meta.uma = 0;
                        meta.teamChecked = false;
                        meta.lastVisible = false;
                        continue;
                    }
                    if (!same_ptr(meta.uma, uma)) {
                        meta.uma = uma;
                        meta.teamChecked = false;
                    }
                }

                // Immediate per-frame visibility check: stop immediately on hidden/decoy entities
                meta.lastVisible = (g_kpm.rpm<uint8_t>(pid, meta.uma + prof->umaVisible) != 0);
                if (!meta.lastVisible) continue;

                if (!meta.teamChecked) {
                    uint64_t umaData = g_kpm.rpm<uint64_t>(pid, meta.uma + prof->umaData);
                    if (!is_valid_ptr(umaData)) continue;
                    meta.isTeammate = g_kpm.rpm<uint8_t>(pid, umaData + prof->umaDataTeammate) != 0;
                    meta.teamChecked = true;
                }
                if (meta.isTeammate) continue;

                // Always verify live HP so dead/zero-HP decoy entities never pass even when Health UI is off
                {
                    int32_t chp = 0, mhp = 200;
                    meta.lastHpValid = read_health_cached(pid, span, *prof, meta, chp, mhp);
                    if (meta.lastHpValid) { meta.lastHp = chp; meta.lastMaxHp = mhp; }
                }
                if (meta.lastHpValid && meta.lastHp <= 0) continue;

                if (meta.headFailUntilMs > t0) continue;
                uint64_t headTF = span.at<uint64_t>(prof->playerHeadTF);
                Vec3 headPos{};
                if (!get_node_pos_cached(pid, headTF, meta.headBone, headPos)) {
                    meta.headFailUntilMs = t0 + 500;
                    continue;
                }
                meta.headFailUntilMs = 0;
                if (std::fabs(headPos.x) < 0.05f && std::fabs(headPos.y) < 0.05f && std::fabs(headPos.z) < 0.05f) {
                    continue;
                }

                float dx = headPos.x - camPos.x, dy = headPos.y - camPos.y, dz = headPos.z - camPos.z;
                float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (!std::isfinite(dist) || dist < 0.4f || dist > maxRenderDist) continue;

                uint64_t footTF = span.at<uint64_t>(prof->playerFootTF);
                Vec3 toePos{};
                if (!is_valid_ptr(footTF) || !get_node_pos_cached(pid, footTF, meta.footBone, toePos)) {
                    toePos = { headPos.x, headPos.y - 1.65f, headPos.z };
                }
                float bdx = headPos.x - toePos.x, bdy = headPos.y - toePos.y, bdz = headPos.z - toePos.z;
                float bodySpanSq = bdx * bdx + bdy * bdy + bdz * bdz;
                if (!std::isfinite(bodySpanSq) || bodySpanSq < 0.04f || bodySpanSq > 12.25f) continue;

                // Camera frustum & screen-bounds culling: do not process off-screen entities
                if (sw > 0 && sh > 0) {
                    float hx = 0.0f, hy = 0.0f, tx = 0.0f, ty = 0.0f;
                    bool headOn = world_to_screen(work.viewMatrix, headPos.x, headPos.y + 0.18f, headPos.z, sw, sh, hx, hy);
                    bool toeOn  = world_to_screen(work.viewMatrix, toePos.x, toePos.y - 0.08f, toePos.z, sw, sh, tx, ty);
                    if (!headOn && !toeOn) continue;

                    const float marginX = static_cast<float>(sw) * 0.06f;
                    const float marginY = static_cast<float>(sh) * 0.06f;
                    if (headOn && toeOn) {
                        float topY = std::min(hy, ty), botY = std::max(hy, ty);
                        float boxW = std::max(14.0f, (botY - topY) * 0.52f);
                        float cxBox = (hx + tx) * 0.5f;
                        float leftX = cxBox - boxW * 0.5f, rightX = cxBox + boxW * 0.5f;
                        if (rightX < -marginX || leftX > static_cast<float>(sw) + marginX ||
                            botY < -marginY || topY > static_cast<float>(sh) + marginY) {
                            continue;
                        }
                    } else {
                        float px = headOn ? hx : tx;
                        float py = headOn ? hy : ty;
                        if (px < -marginX || px > static_cast<float>(sw) + marginX ||
                            py < -marginY || py > static_cast<float>(sh) + marginY) {
                            continue;
                        }
                    }
                }

                if (needKnk && (meta.lastKnkMs == 0 || (t0 - meta.lastKnkMs >= 50))) {
                    meta.lastKnkMs = t0;
                    bool knk = false;
                    if (prof->playerPhyXData != 0 && prof->playerPhyXMaybeDead != 0 && prof->playerPhyXIsKnocked != 0) {
                        if (!is_valid_ptr(meta.phyX)) meta.phyX = g_kpm.rpm<uint64_t>(pid, pAddr + prof->playerPhyXData);
                        if (is_valid_ptr(meta.phyX)) {
                            uint64_t md = g_kpm.rpm<uint64_t>(pid, meta.phyX + prof->playerPhyXMaybeDead);
                            if (is_valid_ptr(md)) knk = (g_kpm.rpm<int32_t>(pid, md + prof->playerPhyXIsKnocked) == 8);
                        }
                    } else {
                        if (prof->playerKnockedBleed != 0) {
                            knk = (g_kpm.rpm<uint8_t>(pid, pAddr + prof->playerKnockedBleed) != 0);
                        }
                        if (!knk && prof->playerShadowState != 0 && prof->playerShadowXPose != 0) {
                            if (!is_valid_ptr(meta.shadowState)) {
                                meta.shadowState = g_kpm.rpm<uint64_t>(pid, pAddr + prof->playerShadowState);
                            }
                            if (is_valid_ptr(meta.shadowState)) {
                                knk = (g_kpm.rpm<int32_t>(pid, meta.shadowState + prof->playerShadowXPose) == 8);
                            }
                        }
                    }
                    meta.lastKnocked = knk;
                }

                if (needName && !meta.nameLoaded) {
                    char nb[32];
                    read_name(pid, span, *prof, nb);
                    meta.name = nb;
                    meta.nameLoaded = true;
                }

                EnemyEntry& rec = work.enemies[outCount++];
                std::memset(&rec, 0, sizeof(rec));
                rec.headX = headPos.x; rec.headY = headPos.y; rec.headZ = headPos.z;
                rec.toeX  = toePos.x;  rec.toeY  = toePos.y;  rec.toeZ  = toePos.z;
                rec.distance  = dist;
                rec.hp        = meta.lastHpValid ? meta.lastHp : 0;
                rec.maxHp     = meta.lastHpValid ? meta.lastMaxHp : 0;
                rec.isBot     = span.at<uint8_t>(prof->playerIsBot) ? 1 : 0;
                rec.isKnocked = meta.lastKnocked ? 1 : 0;
                rec.isVisible = meta.lastVisible ? 1 : 0;
                rec.hpValid   = meta.lastHpValid ? 1 : 0;
                std::strncpy(rec.name, meta.name.c_str(), sizeof(rec.name) - 1);
                rec.addr      = untag_ptr(pAddr);
            }
        }

        // Re-read ViewMatrix right after enemy loop for synchronized AimBot
        uint64_t camInt = g_cachedCamIntPtr.load(std::memory_order_relaxed);
        if (is_valid_ptr(camInt) && try_matrix(pid, camInt, work.viewMatrix)) {
            Vec3 freshCam{};
            if (get_camera_position(work.viewMatrix, freshCam)) {
                work.camPos[0] = freshCam.x; work.camPos[1] = freshCam.y; work.camPos[2] = freshCam.z;
            }
        }

        work.enemyCount = outCount;
        run_native_aim(pid, *prof, work, lockedAimAddr);
        work.loopMs = static_cast<uint32_t>(now_ms() - t0);

        publish(work, DIAG_OK);
        if (work.loopMs < 5) usleep(static_cast<useconds_t>((5 - work.loopMs) * 1000));
    }
}

void engine_start() {
    if (g_running.exchange(true)) return;
    g_scraperThread = std::thread(scraper_loop);
    g_camThread     = std::thread(cam_loop);
}

void engine_stop() {
    if (!g_running.exchange(false)) return;
    if (g_scraperThread.joinable()) g_scraperThread.join();
    if (g_camThread.joinable()) g_camThread.join();
    g_touchAim.destroy();
    std::lock_guard<std::mutex> lk(g_cbMutex);
    if (g_espGlobalRef && g_jvm) {
        JNIEnv* env = nullptr;
        if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) {
            env->DeleteGlobalRef(g_espGlobalRef);
        }
    }
    g_espGlobalRef = nullptr;
    g_postInvalidateMid = nullptr;
}

void engine_set_target(int pid, uint64_t il2cppBase) {
    g_targetPid.store(pid, std::memory_order_relaxed);
    g_targetBase.store(il2cppBase, std::memory_order_relaxed);
}

void engine_set_callbacks(void* jvm, void* espCallbackObj) {
    std::lock_guard<std::mutex> lk(g_cbMutex);
    g_jvm = reinterpret_cast<JavaVM*>(jvm);
    JNIEnv* env = nullptr;
    if (!g_jvm || g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) return;
    if (g_espGlobalRef) {
        env->DeleteGlobalRef(g_espGlobalRef);
        g_espGlobalRef = nullptr;
        g_postInvalidateMid = nullptr;
    }
    if (espCallbackObj) {
        jobject ref = reinterpret_cast<jobject>(espCallbackObj);
        g_espGlobalRef = env->NewGlobalRef(ref);
        jclass cls = env->GetObjectClass(g_espGlobalRef);
        if (cls) {
            g_postInvalidateMid = env->GetMethodID(cls, "onEngineTick", "()V");
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                g_postInvalidateMid = nullptr;
            }
            env->DeleteLocalRef(cls);
        }
    }
}
