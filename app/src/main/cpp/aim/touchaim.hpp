#pragma once
// ============================================================================
// ZERO-WRITE VIRTUAL TOUCH AIMBOT (/dev/uinput)
// Controls screen center smoothly onto target head without writing game memory
// ============================================================================
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

class VirtualTouchAim {
private:
    int  m_fd = -1;
    int  m_w = 0;
    int  m_h = 0;
    bool m_touchDown = false;
    float m_curX = 0.0f;
    float m_curY = 0.0f;
    int32_t m_trackId = 100;
    static constexpr int32_t VIRTUAL_SLOT = 5;

    void emit(uint16_t type, uint16_t code, int32_t value) {
        if (m_fd < 0) return;
        struct input_event ev{};
        ev.type = type;
        ev.code = code;
        ev.value = value;
        ssize_t n = write(m_fd, &ev, sizeof(ev));
        (void)n;
    }

    void setup_abs(uint16_t code, int32_t minVal, int32_t maxVal) {
        struct uinput_abs_setup absSetup{};
        absSetup.code = code;
        absSetup.absinfo.minimum = minVal;
        absSetup.absinfo.maximum = maxVal;
        ioctl(m_fd, UI_ABS_SETUP, &absSetup);
    }

    void reset_anchor() {
        m_curX = m_w * 0.62f;
        m_curY = m_h * 0.35f;
    }

public:
    ~VirtualTouchAim() {
        destroy();
    }

    bool init(int w, int h) {
        if (w <= 0 || h <= 0) return false;
        if (m_fd >= 0 && m_w == w && m_h == h) return true;
        destroy();

        m_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (m_fd < 0) return false;

        m_w = w;
        m_h = h;

        ioctl(m_fd, UI_SET_EVBIT, EV_KEY);
        ioctl(m_fd, UI_SET_EVBIT, EV_ABS);
        ioctl(m_fd, UI_SET_EVBIT, EV_SYN);
        ioctl(m_fd, UI_SET_KEYBIT, BTN_TOUCH);
        ioctl(m_fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);

        ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_SLOT);
        ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID);
        ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_POSITION_X);
        ioctl(m_fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y);

        setup_abs(ABS_MT_SLOT, 0, 9);
        setup_abs(ABS_MT_TRACKING_ID, 0, 65535);
        setup_abs(ABS_MT_POSITION_X, 0, w - 1);
        setup_abs(ABS_MT_POSITION_Y, 0, h - 1);

        struct uinput_setup usetup{};
        usetup.id.bustype = BUS_VIRTUAL;
        usetup.id.vendor  = 0x18D1; // Google
        usetup.id.product = 0x4EE0;
        std::snprintf(usetup.name, UINPUT_MAX_NAME_SIZE, "google_touch");

        if (ioctl(m_fd, UI_DEV_SETUP, &usetup) < 0) {
            // Fallback for older kernels (< 4.5) lacking UI_DEV_SETUP
            struct uinput_user_dev uidev{};
            std::snprintf(uidev.name, UINPUT_MAX_NAME_SIZE, "google_touch");
            uidev.id.bustype = BUS_VIRTUAL;
            uidev.id.vendor  = 0x18D1;
            uidev.id.product = 0x4EE0;
            uidev.absmin[ABS_MT_SLOT]        = 0;
            uidev.absmax[ABS_MT_SLOT]        = 9;
            uidev.absmin[ABS_MT_TRACKING_ID] = 0;
            uidev.absmax[ABS_MT_TRACKING_ID] = 65535;
            uidev.absmin[ABS_MT_POSITION_X]  = 0;
            uidev.absmax[ABS_MT_POSITION_X]  = w - 1;
            uidev.absmin[ABS_MT_POSITION_Y]  = 0;
            uidev.absmax[ABS_MT_POSITION_Y]  = h - 1;
            if (write(m_fd, &uidev, sizeof(uidev)) != static_cast<ssize_t>(sizeof(uidev))) {
                close(m_fd);
                m_fd = -1;
                m_w = 0;
                m_h = 0;
                return false;
            }
        }
        if (ioctl(m_fd, UI_DEV_CREATE) < 0) {
            close(m_fd);
            m_fd = -1;
            m_w = 0;
            m_h = 0;
            return false;
        }

        usleep(100000); // Allow Android EventHub to register virtual touch node
        reset_anchor();
        return true;
    }

    void release() {
        if (m_fd < 0 || !m_touchDown) return;
        emit(EV_ABS, ABS_MT_SLOT, VIRTUAL_SLOT);
        emit(EV_ABS, ABS_MT_TRACKING_ID, -1);
        emit(EV_KEY, BTN_TOUCH, 0);
        emit(EV_SYN, SYN_REPORT, 0);
        m_touchDown = false;
        reset_anchor();
    }

    void move_delta(float dx, float dy) {
        if (m_fd < 0 || m_w <= 0 || m_h <= 0) return;

        // If virtual finger nears screen edge, lift and re-center cleanly
        if (m_touchDown && (m_curX + dx < m_w * 0.52f || m_curX + dx > m_w * 0.94f ||
                            m_curY + dy < m_h * 0.12f || m_curY + dy > m_h * 0.88f)) {
            release();
        }

        if (!m_touchDown) {
            reset_anchor();
            m_trackId = (m_trackId + 1) & 0x7FFF;
            if (m_trackId < 10) m_trackId = 10;
            emit(EV_ABS, ABS_MT_SLOT, VIRTUAL_SLOT);
            emit(EV_ABS, ABS_MT_TRACKING_ID, m_trackId);
            emit(EV_ABS, ABS_MT_POSITION_X, static_cast<int32_t>(m_curX));
            emit(EV_ABS, ABS_MT_POSITION_Y, static_cast<int32_t>(m_curY));
            emit(EV_KEY, BTN_TOUCH, 1);
            emit(EV_SYN, SYN_REPORT, 0);
            m_touchDown = true;
        }

        m_curX = std::clamp(m_curX + dx, 0.0f, static_cast<float>(m_w - 1));
        m_curY = std::clamp(m_curY + dy, 0.0f, static_cast<float>(m_h - 1));
        emit(EV_ABS, ABS_MT_SLOT, VIRTUAL_SLOT);
        emit(EV_ABS, ABS_MT_POSITION_X, static_cast<int32_t>(m_curX));
        emit(EV_ABS, ABS_MT_POSITION_Y, static_cast<int32_t>(m_curY));
        emit(EV_SYN, SYN_REPORT, 0);
    }

    void destroy() {
        if (m_fd >= 0) {
            release();
            usleep(5000);
            ioctl(m_fd, UI_DEV_DESTROY);
            close(m_fd);
            m_fd = -1;
        }
        m_w = 0;
        m_h = 0;
    }
};
