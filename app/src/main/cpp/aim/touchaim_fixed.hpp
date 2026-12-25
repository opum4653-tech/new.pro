#pragma once
// ============================================================================
// ZERO-WRITE VIRTUAL TOUCH AIM (/dev/uinput — Real Touchscreen Hardware Clone)
// Clones device's real INPUT_PROP_DIRECT touchscreen name & USB/I2C IDs,
// uses atomic single-write event batching + BTN_TOOL_FINGER + clean UP/DOWN/MOVE
// ============================================================================
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "obf.hpp"

class VirtualTouchAim {
public:
    static constexpr float WIN_L = 0.56f;
    static constexpr float WIN_R = 0.94f;
    static constexpr float WIN_T = 0.16f;
    static constexpr float WIN_B = 0.84f;

private:
    int      m_fd  = -1;
    int      m_w   = 0;
    int      m_h   = 0;
    bool     m_down = false;
    bool     m_enabled = true;
    float    m_x = 0.0f;
    float    m_y = 0.0f;
    float    m_sensX = 1.0f;
    float    m_sensY = 1.0f;
    int32_t  m_tid = 100;

    int64_t  m_lastWriteMs  = 0;
    int64_t  m_lastAnchorMs = 0;

    char     m_devName[80]  = "fts_ts";
    uint16_t m_busType      = BUS_I2C;
    uint16_t m_vendor       = 0x2808;
    uint16_t m_product      = 0x0102;
    uint16_t m_version      = 1;

    static constexpr int32_t SLOT = 0;
    static constexpr int64_t IDLE_RELEASE_MS = 260;
    static constexpr int64_t RECENTER_COOLDOWN_MS = 45;

    static int64_t nowMs() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    static bool hasBit(const unsigned long* bits, unsigned int bit) {
        constexpr unsigned int bpl = sizeof(unsigned long) * 8;
        return (bits[bit / bpl] & (1UL << (bit % bpl))) != 0;
    }

    // Clone the device's real physical touchscreen identity so InputManager /
    // /proc/bus/input/devices matches native hardware instead of a hardcoded fake ID.
    void detectRealTouchProfile() {
        {
            auto defName = OBF("fts_ts");
            std::snprintf(m_devName, sizeof(m_devName), "%s", defName.c_str());
        }
        m_busType = BUS_I2C;
        m_vendor  = 0x2808;
        m_product = 0x0102;
        m_version = 1;

        auto evFmt = OBF("/dev/input/event%d");
        for (int i = 0; i < 32; ++i) {
            char path[32];
            std::snprintf(path, sizeof(path), evFmt.c_str(), i);
            int fd = ::open(path, O_RDONLY | O_CLOEXEC);
            ::sec::wipe(path, sizeof(path));
            if (fd < 0) continue;

            unsigned long propBits[(INPUT_PROP_MAX + 63) / 64]{};
            unsigned long absBits[(ABS_MAX + 63) / 64]{};
            bool isDirect = (ioctl(fd, EVIOCGPROP(sizeof(propBits)), propBits) >= 0) &&
                            hasBit(propBits, INPUT_PROP_DIRECT);
            bool hasMtX = (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits) >= 0) &&
                          hasBit(absBits, ABS_MT_POSITION_X) &&
                          hasBit(absBits, ABS_MT_POSITION_Y);

            if (isDirect && hasMtX) {
                char name[80]{};
                struct input_id id{};
                if (ioctl(fd, EVIOCGID, &id) == 0 && id.bustype != BUS_VIRTUAL) {
                    if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && name[0]) {
                        std::snprintf(m_devName, sizeof(m_devName), "%s", name);
                    }
                    m_busType = id.bustype;
                    m_vendor  = id.vendor;
                    m_product = id.product;
                    m_version = id.version;
                    ::close(fd);
                    return;
                }
            }
            ::close(fd);
        }
    }

    bool writeBatch(const struct input_event* evs, size_t count) {
        if (m_fd < 0 || !evs || count == 0) return false;
        const size_t bytes = count * sizeof(struct input_event);
        for (int i = 0; i < 8; ++i) {
            ssize_t n = ::write(m_fd, evs, bytes);
            if (n == static_cast<ssize_t>(bytes)) return true;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                ::usleep(200);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        return false;
    }

    bool setup_abs(uint16_t code, int32_t lo, int32_t hi) {
        struct uinput_abs_setup as{};
        as.code = code;
        as.absinfo.minimum = lo;
        as.absinfo.maximum = hi;
        as.absinfo.fuzz = 0;
        as.absinfo.flat = 0;
        as.absinfo.resolution = 1;
        return ioctl(m_fd, UI_ABS_SETUP, &as) == 0;
    }

    bool waitNodeReady(int timeoutMs) {
        const int64_t t0 = nowMs();
        auto devPath = OBF("/proc/bus/input/devices");
        do {
            FILE* f = std::fopen(devPath.c_str(), "r");
            if (f) {
                char line[512];
                bool found = false;
                while (std::fgets(line, sizeof(line), f)) {
                    if (std::strstr(line, m_devName) != nullptr) { found = true; break; }
                }
                ::sec::wipe(line, sizeof(line));
                std::fclose(f);
                if (found) return true;
            }
            ::usleep(20000);
        } while (nowMs() - t0 < timeoutMs);
        return false;
    }

    void resetAnchor() {
        uint64_t seed = static_cast<uint64_t>(nowMs()) ^ (static_cast<uint64_t>(m_tid) * 2654435761ULL);
        float jx = static_cast<float>(static_cast<int>(seed % 25ULL) - 12);
        float jy = static_cast<float>(static_cast<int>((seed >> 8) % 25ULL) - 12);
        m_x = m_w * (WIN_L + WIN_R) * 0.5f + jx;
        m_y = m_h * (WIN_T + WIN_B) * 0.5f + jy;
    }

    bool moveTo(float x, float y) {
        struct input_event evs[5]{};
        evs[0].type = EV_ABS; evs[0].code = ABS_MT_SLOT;       evs[0].value = SLOT;
        evs[1].type = EV_ABS; evs[1].code = ABS_MT_POSITION_X; evs[1].value = static_cast<int32_t>(std::lround(x));
        evs[2].type = EV_ABS; evs[2].code = ABS_MT_POSITION_Y; evs[2].value = static_cast<int32_t>(std::lround(y));
        evs[3].type = EV_ABS; evs[3].code = ABS_MT_TOUCH_MAJOR;evs[3].value = 10 + static_cast<int32_t>((m_tid + std::lround(x)) & 3);
        evs[4].type = EV_SYN; evs[4].code = SYN_REPORT;        evs[4].value = 0;
        if (!writeBatch(evs, 5)) return false;
        m_x = x;
        m_y = y;
        m_lastWriteMs = nowMs();
        return true;
    }

    bool beginTouch() {
        m_tid = (m_tid + 1) & 0x7FFF;
        if (m_tid < 10) m_tid = 10;
        struct input_event evs[9]{};
        evs[0].type = EV_ABS; evs[0].code = ABS_MT_SLOT;        evs[0].value = SLOT;
        evs[1].type = EV_ABS; evs[1].code = ABS_MT_TRACKING_ID; evs[1].value = m_tid;
        evs[2].type = EV_ABS; evs[2].code = ABS_MT_POSITION_X;  evs[2].value = static_cast<int32_t>(std::lround(m_x));
        evs[3].type = EV_ABS; evs[3].code = ABS_MT_POSITION_Y;  evs[3].value = static_cast<int32_t>(std::lround(m_y));
        evs[4].type = EV_ABS; evs[4].code = ABS_MT_TOUCH_MAJOR; evs[4].value = 10 + (m_tid % 5);
        evs[5].type = EV_ABS; evs[5].code = ABS_MT_PRESSURE;    evs[5].value = 52 + (m_tid % 17);
        evs[6].type = EV_KEY; evs[6].code = BTN_TOUCH;          evs[6].value = 1;
        evs[7].type = EV_KEY; evs[7].code = BTN_TOOL_FINGER;    evs[7].value = 1;
        evs[8].type = EV_SYN; evs[8].code = SYN_REPORT;         evs[8].value = 0;
        if (!writeBatch(evs, 9)) return false;
        m_down = true;
        m_lastAnchorMs = nowMs();
        m_lastWriteMs  = m_lastAnchorMs;
        return true;
    }

public:
    VirtualTouchAim() = default;
    ~VirtualTouchAim() { destroy(); }
    VirtualTouchAim(const VirtualTouchAim&) = delete;
    VirtualTouchAim& operator=(const VirtualTouchAim&) = delete;

    bool init(int w, int h) {
        if (w <= 0 || h <= 0) return false;
        if (m_fd >= 0 && m_w == w && m_h == h) return true;
        destroy();

        detectRealTouchProfile();
        m_w = w;
        m_h = h;

        {
            auto uinPath = OBF("/dev/uinput");
            m_fd = ::open(uinPath.c_str(), O_WRONLY | O_CLOEXEC);
        }
        if (m_fd < 0) { m_w = 0; m_h = 0; return false; }

        bool bits = true;
        bits &= ioctl(m_fd, UI_SET_EVBIT, EV_KEY) == 0;
        bits &= ioctl(m_fd, UI_SET_EVBIT, EV_ABS) == 0;
        bits &= ioctl(m_fd, UI_SET_EVBIT, EV_SYN) == 0;
        bits &= ioctl(m_fd, UI_SET_KEYBIT, BTN_TOUCH) == 0;
        bits &= ioctl(m_fd, UI_SET_KEYBIT, BTN_TOOL_FINGER) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_SLOT) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_POSITION_X) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_TOUCH_MAJOR) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_PRESSURE) == 0;
        if (!bits) { closeDev(); return false; }

        const bool direct = ioctl(m_fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT) == 0;

        bool absOk = setup_abs(ABS_MT_SLOT, 0, 9);
        absOk &= setup_abs(ABS_MT_TRACKING_ID, 0, 0xFFFF);
        absOk &= setup_abs(ABS_MT_POSITION_X, 0, m_w - 1);
        absOk &= setup_abs(ABS_MT_POSITION_Y, 0, m_h - 1);
        absOk &= setup_abs(ABS_MT_TOUCH_MAJOR, 0, 255);
        absOk &= setup_abs(ABS_MT_PRESSURE, 0, 255);

        bool devOk = false;
#ifdef UI_DEV_SETUP
        if (absOk) {
            struct uinput_setup us{};
            us.id.bustype = m_busType;
            us.id.vendor  = m_vendor;
            us.id.product = m_product;
            us.id.version = m_version;
            std::snprintf(us.name, sizeof(us.name), "%s", m_devName);
            devOk = ioctl(m_fd, UI_DEV_SETUP, &us) == 0;
        }
#endif
        if (!devOk) {
            struct uinput_user_dev ud{};
            std::snprintf(ud.name, sizeof(ud.name), "%s", m_devName);
            ud.id.bustype = m_busType;
            ud.id.vendor  = m_vendor;
            ud.id.product = m_product;
            ud.id.version = m_version;
            ud.absmin[ABS_MT_SLOT]        = 0;  ud.absmax[ABS_MT_SLOT]        = 9;
            ud.absmin[ABS_MT_TRACKING_ID] = 0;  ud.absmax[ABS_MT_TRACKING_ID] = 0xFFFF;
            ud.absmin[ABS_MT_POSITION_X]  = 0;  ud.absmax[ABS_MT_POSITION_X]  = m_w - 1;
            ud.absmin[ABS_MT_POSITION_Y]  = 0;  ud.absmax[ABS_MT_POSITION_Y]  = m_h - 1;
            ud.absmin[ABS_MT_TOUCH_MAJOR] = 0;  ud.absmax[ABS_MT_TOUCH_MAJOR] = 255;
            ud.absmin[ABS_MT_PRESSURE]    = 0;  ud.absmax[ABS_MT_PRESSURE]    = 255;
            devOk = ::write(m_fd, &ud, sizeof(ud)) == static_cast<ssize_t>(sizeof(ud));
        }
        if (!devOk || ioctl(m_fd, UI_DEV_CREATE) < 0) { closeDev(); return false; }

        if (!waitNodeReady(1200)) { closeDev(); return false; }
        (void)direct;

        resetAnchor();
        return true;
    }

    void setSensitivity(float sx, float sy) {
        if (sx > 0.0f) m_sensX = sx;
        if (sy > 0.0f) m_sensY = sy;
    }

    void setEnabled(bool on) {
        if (m_enabled == on) return;
        m_enabled = on;
        if (!on) release();
    }

    void tick() {
        if (m_fd < 0) return;
        if (m_down && nowMs() - m_lastWriteMs > IDLE_RELEASE_MS) release();
    }

    void move_delta(float dx, float dy) {
        if (m_fd < 0 || m_w <= 0 || m_h <= 0) return;
        if (!m_enabled) { release(); return; }
        tick();

        const float vx = dx * m_sensX;
        const float vy = dy * m_sensY;
        const float L = m_w * WIN_L, R = m_w * WIN_R;
        const float T = m_h * WIN_T, B = m_h * WIN_B;

        float nx = m_x + vx;
        float ny = m_y + vy;

        if (m_down && (nx < L || nx > R || ny < T || ny > B)) {
            if (nowMs() - m_lastAnchorMs >= RECENTER_COOLDOWN_MS) {
                release();
                return;
            } else {
                nx = std::clamp(nx, L, R);
                ny = std::clamp(ny, T, B);
            }
        }

        nx = std::clamp(nx, 1.0f, static_cast<float>(m_w - 2));
        ny = std::clamp(ny, 1.0f, static_cast<float>(m_h - 2));

        if (!m_down) {
            beginTouch();
            return;
        }
        moveTo(nx, ny);
    }

    void release() {
        if (m_fd < 0 || !m_down) return;
        struct input_event evs[7]{};
        evs[0].type = EV_ABS; evs[0].code = ABS_MT_SLOT;        evs[0].value = SLOT;
        evs[1].type = EV_ABS; evs[1].code = ABS_MT_TRACKING_ID; evs[1].value = -1;
        evs[2].type = EV_ABS; evs[2].code = ABS_MT_TOUCH_MAJOR; evs[2].value = 0;
        evs[3].type = EV_ABS; evs[3].code = ABS_MT_PRESSURE;    evs[3].value = 0;
        evs[4].type = EV_KEY; evs[4].code = BTN_TOUCH;          evs[4].value = 0;
        evs[5].type = EV_KEY; evs[5].code = BTN_TOOL_FINGER;    evs[5].value = 0;
        evs[6].type = EV_SYN; evs[6].code = SYN_REPORT;         evs[6].value = 0;
        writeBatch(evs, 7);
        m_down = false;
        resetAnchor();
    }

    bool valid() const { return m_fd >= 0; }

    void destroy() {
        if (m_fd >= 0) {
            release();
            ioctl(m_fd, UI_DEV_DESTROY);
            closeDev();
        }
        m_w = 0;
        m_h = 0;
    }

private:
    void closeDev() {
        if (m_fd >= 0) { ::close(m_fd); m_fd = -1; }
        ::sec::wipe(m_devName, sizeof(m_devName));
        m_down = false;
    }
};
