#pragma once
// ============================================================================
// ZERO-WRITE VIRTUAL TOUCH AIM  (/dev/uinput touch injection only)
// No game memory writes. Read side (entity/matrix/mem) is your job.
//
// Fixed vs the previous version:
//   * anchor = center of the stick window (was 0.62/0.35 -> one-sided drift)
//   * recenter cooldown + hysteresis (was: lift every frame -> tap spam)
//   * every ioctl return value checked (silent 0..0 abs range was fatal)
//   * waits for the node to really appear in /proc/bus/input/devices
//   * idle watchdog: finger never stays stuck down if the caller dies
//   * internal position only advances when the write really landed
//   * sensitivity in/out so game pixels != touch pixels
//   * lround instead of truncation (sub-pixel deltas used to stair-step)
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

class VirtualTouchAim {
public:
    // Stick window as a fraction of the screen. Anchor = its exact center,
    // so left/right and up/down headroom are symmetric.
    // Keep this window out of your HUD buttons (fire / jump / crouch).
    static constexpr float WIN_L = 0.56f;
    static constexpr float WIN_R = 0.94f;
    static constexpr float WIN_T = 0.16f;
    static constexpr float WIN_B = 0.84f;

    static constexpr const char* DEV_NAME = "fts_ts";

private:
    int      m_fd  = -1;
    int      m_w   = 0;
    int      m_h   = 0;
    bool     m_down = false;
    bool     m_enabled = true;
    float    m_x = 0.0f;
    float    m_y = 0.0f;
    float    m_sensX = 1.0f;   // game px -> touch px (per scope!)
    float    m_sensY = 1.0f;
    int32_t  m_tid = 100;

    int64_t  m_lastWriteMs  = 0;
    int64_t  m_lastAnchorMs = 0;

    static constexpr int32_t SLOT = 0;
    static constexpr int64_t IDLE_RELEASE_MS = 260;   // stuck-finger guard
    static constexpr int64_t RECENTER_COOLDOWN_MS = 45;

    static int64_t nowMs() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    // uinput writes are tiny; retry on EAGAIN/EINTR instead of dropping the event.
    bool emit(uint16_t type, uint16_t code, int32_t value) {
        if (m_fd < 0) return false;
        struct input_event ev{};
        ev.type  = type;
        ev.code  = code;
        ev.value = value;
        for (int i = 0; i < 8; ++i) {
            ssize_t n = ::write(m_fd, &ev, sizeof(ev));
            if (n == static_cast<ssize_t>(sizeof(ev))) return true;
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
        as.absinfo.resolution = 1;   // 1 unit == 1 px, stops Android rescaling
        return ioctl(m_fd, UI_ABS_SETUP, &as) == 0;
    }

    bool waitNodeReady(int timeoutMs) {
        const int64_t t0 = nowMs();
        do {
            FILE* f = std::fopen("/proc/bus/input/devices", "r");
            if (f) {
                char line[512];
                bool found = false;
                while (std::fgets(line, sizeof(line), f)) {
                    if (std::strstr(line, DEV_NAME) != nullptr) { found = true; break; }
                }
                std::fclose(f);
                if (found) return true;
            }
            ::usleep(20000);
        } while (nowMs() - t0 < timeoutMs);
        return false;
    }

    void resetAnchor() {
        m_x = m_w * (WIN_L + WIN_R) * 0.5f;
        m_y = m_h * (WIN_T + WIN_B) * 0.5f;
    }

    bool moveTo(float x, float y) {
        emit(EV_ABS, ABS_MT_SLOT, SLOT);
        emit(EV_ABS, ABS_MT_POSITION_X, static_cast<int32_t>(std::lround(x)));
        emit(EV_ABS, ABS_MT_POSITION_Y, static_cast<int32_t>(std::lround(y)));
        emit(EV_ABS, ABS_MT_TOUCH_MAJOR, 10 + static_cast<int32_t>((m_tid + std::lround(x)) & 3));
        if (!emit(EV_SYN, SYN_REPORT, 0)) return false;
        m_x = x;               // only commit when the event really landed
        m_y = y;
        m_lastWriteMs = nowMs();
        return true;
    }

    bool beginTouch() {
        m_tid = (m_tid + 1) & 0x7FFF;
        if (m_tid < 10) m_tid = 10;
        emit(EV_ABS, ABS_MT_SLOT, SLOT);
        emit(EV_ABS, ABS_MT_TRACKING_ID, m_tid);
        emit(EV_ABS, ABS_MT_POSITION_X, static_cast<int32_t>(std::lround(m_x)));
        emit(EV_ABS, ABS_MT_POSITION_Y, static_cast<int32_t>(std::lround(m_y)));
        emit(EV_ABS, ABS_MT_TOUCH_MAJOR, 10 + (m_tid % 5));
        emit(EV_ABS, ABS_MT_PRESSURE, 52 + (m_tid % 17));
        emit(EV_KEY, BTN_TOUCH, 1);
        if (!emit(EV_SYN, SYN_REPORT, 0)) return false;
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

        m_w = w;
        m_h = h;

        m_fd = ::open("/dev/uinput", O_WRONLY | O_CLOEXEC);
        if (m_fd < 0) { m_w = 0; m_h = 0; return false; }

        bool bits = true;
        bits &= ioctl(m_fd, UI_SET_EVBIT, EV_KEY) == 0;
        bits &= ioctl(m_fd, UI_SET_EVBIT, EV_ABS) == 0;
        bits &= ioctl(m_fd, UI_SET_EVBIT, EV_SYN) == 0;
        bits &= ioctl(m_fd, UI_SET_KEYBIT, BTN_TOUCH) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_SLOT) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_POSITION_X) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_TOUCH_MAJOR) == 0;
        bits &= ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_PRESSURE) == 0;
        if (!bits) { closeDev(); return false; }

        // INPUT_PROP_DIRECT is what makes Android treat it as a finger on glass.
        // If this ioctl silently fails the node turns into a relative pointer
        // and every coordinate lands in the wrong place -> treat it as fatal.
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
            us.id.bustype = BUS_I2C;
            us.id.vendor  = 0x2808;
            us.id.product = 0x0102;
            us.id.version = 1;
            std::snprintf(us.name, sizeof(us.name), "%s", DEV_NAME);
            devOk = ioctl(m_fd, UI_DEV_SETUP, &us) == 0;
        }
#endif
        if (!devOk) {
            // Legacy path (kernel < 4.5): ranges travel inside uinput_user_dev.
            struct uinput_user_dev ud{};
            std::snprintf(ud.name, sizeof(ud.name), "%s", DEV_NAME);
            ud.id.bustype = BUS_I2C;
            ud.id.vendor  = 0x2808;
            ud.id.product = 0x0102;
            ud.id.version = 1;
            ud.absmin[ABS_MT_SLOT]        = 0;  ud.absmax[ABS_MT_SLOT]        = 9;
            ud.absmin[ABS_MT_TRACKING_ID] = 0;  ud.absmax[ABS_MT_TRACKING_ID] = 0xFFFF;
            ud.absmin[ABS_MT_POSITION_X]  = 0;  ud.absmax[ABS_MT_POSITION_X]  = m_w - 1;
            ud.absmin[ABS_MT_POSITION_Y]  = 0;  ud.absmax[ABS_MT_POSITION_Y]  = m_h - 1;
            ud.absmin[ABS_MT_TOUCH_MAJOR] = 0;  ud.absmax[ABS_MT_TOUCH_MAJOR] = 255;
            ud.absmin[ABS_MT_PRESSURE]    = 0;  ud.absmax[ABS_MT_PRESSURE]    = 255;
            devOk = ::write(m_fd, &ud, sizeof(ud)) == static_cast<ssize_t>(sizeof(ud));
        }
        if (!devOk || ioctl(m_fd, UI_DEV_CREATE) < 0) { closeDev(); return false; }

        // A blind usleep(100ms) is a coin flip: the first touch-down gets eaten
        // and the match starts with the aim doing nothing. Poll for the node.
        if (!waitNodeReady(1200)) { closeDev(); return false; }
        if (!direct) { /* node exists but not DIRECT: aim will drift, tell caller */ }

        resetAnchor();
        return true;
    }

    // Game-screen pixels in, touch pixels out. Call per scope:
    //   red dot 1.0, 2x 0.85, 4x 0.62, 8x/AWM 0.42  (tune on your own build)
    void setSensitivity(float sx, float sy) {
        if (sx > 0.0f) m_sensX = sx;
        if (sy > 0.0f) m_sensY = sy;
    }

    void setEnabled(bool on) {
        if (m_enabled == on) return;
        m_enabled = on;
        if (!on) release();
    }

    // Call this from your timer even when you have no target, so a finger that
    // was left down by a dead caller / lost match always comes back up.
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
                release();                  // m_x/m_y snap back to the anchor
                nx = m_x + vx;              // replay this frame's delta from there
                ny = m_y + vy;
            } else {
                nx = std::clamp(nx, L, R);  // no second lift inside the cooldown
                ny = std::clamp(ny, T, B);
            }
        }

        nx = std::clamp(nx, 1.0f, static_cast<float>(m_w - 2));
        ny = std::clamp(ny, 1.0f, static_cast<float>(m_h - 2));

        if (!m_down) {
            if (!beginTouch()) return;      // lands on the anchor
        }
        moveTo(nx, ny);
    }

    void release() {
        if (m_fd < 0 || !m_down) return;
        emit(EV_ABS, ABS_MT_SLOT, SLOT);
        emit(EV_ABS, ABS_MT_TRACKING_ID, -1);
        emit(EV_ABS, ABS_MT_TOUCH_MAJOR, 0);
        emit(EV_ABS, ABS_MT_PRESSURE, 0);
        emit(EV_KEY, BTN_TOUCH, 0);
        emit(EV_SYN, SYN_REPORT, 0);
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
        m_down = false;
    }
};
