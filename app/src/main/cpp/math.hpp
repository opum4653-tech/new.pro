#pragma once
// ============================================================================
// UNITY TRANSFORM & QUATERNION MATH (C++ NATIVE)
// ============================================================================
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "memory.hpp"

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};

struct Vec4 {
    float x = 0.f, y = 0.f, z = 0.f, w = 0.f;
};

struct TransformMatrix {
    Vec4 pos;
    Vec4 rot;
    Vec4 scale;
};

static inline bool is_valid_ptr(uint64_t p) {
    return p > 0x10000ULL && p < 0x0000FFFFFFFFFFFFULL;
}

static inline bool is_valid_matrix(const float* m) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m[i])) return false;
    }
    float col1 = std::fabs(m[0]) + std::fabs(m[4]) + std::fabs(m[8]);
    float col2 = std::fabs(m[1]) + std::fabs(m[5]) + std::fabs(m[9]);
    float col4 = std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]) + std::fabs(m[15]);
    return (col1 > 0.05f && col2 > 0.05f && col4 > 0.05f);
}

static inline bool eval_unity_transform(
    KpmClient& kpm, int pid, uint64_t matrices, uint64_t indices, int32_t index, Vec3& outPos) {
    if (!is_valid_ptr(matrices) || !is_valid_ptr(indices) || index < 0 || index > 20000) {
        return false;
    }

    // Fast 2-syscall batched path when rig fits inside 80 bones
    if (index < 80) {
        int32_t idxArr[80];
        if (kpm.read_mem(pid, indices, idxArr, sizeof(idxArr))) {
            int chain[50];
            int count = 0;
            int minIdx = index, maxIdx = index;
            int32_t cur = idxArr[index];
            bool inRange = true;
            while (count < 50 && cur >= 0 && cur <= 20000) {
                if (cur >= 80) { inRange = false; break; }
                chain[count++] = cur;
                if (cur < minIdx) minIdx = cur;
                if (cur > maxIdx) maxIdx = cur;
                cur = idxArr[cur];
            }
            if (inRange && cur < 0 && (maxIdx - minIdx + 1) <= 84) {
                TransformMatrix batch[84];
                size_t spanBytes = static_cast<size_t>(maxIdx - minIdx + 1) * sizeof(TransformMatrix);
                if (kpm.read_mem(pid, matrices + static_cast<uint64_t>(minIdx) * sizeof(TransformMatrix),
                                 batch, spanBytes)) {
                    float rx = batch[index - minIdx].pos.x;
                    float ry = batch[index - minIdx].pos.y;
                    float rz = batch[index - minIdx].pos.z;
                    for (int k = 0; k < count; ++k) {
                        const TransformMatrix& b = batch[chain[k] - minIdx];
                        float vx = rx * b.scale.x;
                        float vy = ry * b.scale.y;
                        float vz = rz * b.scale.z;

                        float tx = 2.0f * (b.rot.y * vz - b.rot.z * vy);
                        float ty = 2.0f * (b.rot.z * vx - b.rot.x * vz);
                        float tz = 2.0f * (b.rot.x * vy - b.rot.y * vx);

                        rx = b.pos.x + vx + b.rot.w * tx + (b.rot.y * tz - b.rot.z * ty);
                        ry = b.pos.y + vy + b.rot.w * ty + (b.rot.z * tx - b.rot.x * tz);
                        rz = b.pos.z + vz + b.rot.w * tz + (b.rot.x * ty - b.rot.y * tx);
                    }
                    if (std::isfinite(rx) && std::isfinite(ry) && std::isfinite(rz)) {
                        outPos = { rx, ry, rz };
                        return true;
                    }
                }
            }
        }
    }

    TransformMatrix tm{};
    if (!kpm.read_mem(pid, matrices + static_cast<uint64_t>(index) * sizeof(TransformMatrix), &tm, sizeof(tm))) {
        return false;
    }
    float rx = tm.pos.x, ry = tm.pos.y, rz = tm.pos.z;
    int32_t parentIdx = -1;
    if (!kpm.read_mem(pid, indices + static_cast<uint64_t>(index) * 4ULL, &parentIdx, sizeof(parentIdx))) {
        return false;
    }

    for (int depth = 0; depth < 50 && parentIdx >= 0 && parentIdx <= 20000; ++depth) {
        if (!kpm.read_mem(pid, matrices + static_cast<uint64_t>(parentIdx) * sizeof(TransformMatrix), &tm, sizeof(tm))) {
            break;
        }
        float vx = rx * tm.scale.x;
        float vy = ry * tm.scale.y;
        float vz = rz * tm.scale.z;

        float tx = 2.0f * (tm.rot.y * vz - tm.rot.z * vy);
        float ty = 2.0f * (tm.rot.z * vx - tm.rot.x * vz);
        float tz = 2.0f * (tm.rot.x * vy - tm.rot.y * vx);

        rx = tm.pos.x + vx + tm.rot.w * tx + (tm.rot.y * tz - tm.rot.z * ty);
        ry = tm.pos.y + vy + tm.rot.w * ty + (tm.rot.z * tx - tm.rot.x * tz);
        rz = tm.pos.z + vz + tm.rot.w * tz + (tm.rot.x * ty - tm.rot.y * tx);

        if (!kpm.read_mem(pid, indices + static_cast<uint64_t>(parentIdx) * 4ULL, &parentIdx, sizeof(parentIdx))) {
            break;
        }
    }

    if (!std::isfinite(rx) || !std::isfinite(ry) || !std::isfinite(rz)) return false;
    outPos = { rx, ry, rz };
    return true;
}

static inline bool get_camera_position(const float* m, Vec3& outPos) {
    float a11 = m[0], a12 = m[4], a13 = m[8],  b1 = -m[12];
    float a21 = m[1], a22 = m[5], a23 = m[9],  b2 = -m[13];
    float a31 = m[3], a32 = m[7], a33 = m[11], b3 = -m[15];

    float det = a11 * (a22 * a33 - a23 * a32) -
                a12 * (a21 * a33 - a23 * a31) +
                a13 * (a21 * a32 - a22 * a31);
    if (std::fabs(det) < 1e-4f || !std::isfinite(det)) return false;
    float inv = 1.0f / det;

    float cx = (b1 * (a22 * a33 - a23 * a32) - a12 * (b2 * a33 - a23 * b3) + a13 * (b2 * a32 - a22 * b3)) * inv;
    float cy = (a11 * (b2 * a33 - a23 * b3) - b1 * (a21 * a33 - a23 * a31) + a13 * (a21 * b3 - b2 * a31)) * inv;
    float cz = (a11 * (a22 * b3 - b2 * a32) - a12 * (a21 * b3 - b2 * a31) + b1 * (a21 * a32 - a22 * a31)) * inv;
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz)) return false;

    outPos = { cx, cy, cz };
    return true;
}

static inline bool world_to_screen(
    const float* m, float wx, float wy, float wz, int sw, int sh, float& outX, float& outY) {
    float w = m[3] * wx + m[7] * wy + m[11] * wz + m[15];
    if (w < 0.01f || !std::isfinite(w)) return false;
    float x = m[0] * wx + m[4] * wy + m[8]  * wz + m[12];
    float y = m[1] * wx + m[5] * wy + m[9]  * wz + m[13];
    outX = (sw * 0.5f) * (1.0f + x / w);
    outY = (sh * 0.5f) * (1.0f - y / w);
    return std::isfinite(outX) && std::isfinite(outY);
}

static inline bool look_rotation(float dx, float dy, float dz, float outQ[4]) {
    float lenSq = dx * dx + dy * dy + dz * dz;
    if (lenSq < 1e-8f) return false;
    float invLen = 1.0f / std::sqrt(lenSq);
    float fx = dx * invLen, fy = dy * invLen, fz = dz * invLen;

    float rx = fz, ry = 0.0f, rz = -fx;
    float rLenSq = rx * rx + rz * rz;
    if (rLenSq < 1e-8f) { rx = 1.0f; rz = 0.0f; }
    else { float rInv = 1.0f / std::sqrt(rLenSq); rx *= rInv; rz *= rInv; }

    float ux = fy * rz - fz * ry;
    float uy = fz * rx - fx * rz;
    float uz = fx * ry - fy * rx;

    float m00 = rx, m01 = ux, m02 = fx;
    float m10 = ry, m11 = uy, m12 = fy;
    float m20 = rz, m21 = uz, m22 = fz;

    float trace = m00 + m11 + m22;
    float qx, qy, qz, qw;
    if (trace > 0.0f) {
        float s = std::sqrt(trace + 1.0f) * 2.0f;
        qw = 0.25f * s; qx = (m21 - m12) / s; qy = (m02 - m20) / s; qz = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        qw = (m21 - m12) / s; qx = 0.25f * s; qy = (m01 + m10) / s; qz = (m02 + m20) / s;
    } else if (m11 > m22) {
        float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        qw = (m02 - m20) / s; qx = (m01 + m10) / s; qy = 0.25f * s; qz = (m12 + m21) / s;
    } else {
        float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        qw = (m10 - m01) / s; qx = (m02 + m20) / s; qy = (m12 + m21) / s; qz = 0.25f * s;
    }

    float norm = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (norm < 1e-6f || !std::isfinite(norm)) return false;
    outQ[0] = qx / norm; outQ[1] = qy / norm; outQ[2] = qz / norm; outQ[3] = qw / norm;
    return true;
}

static inline bool slerp_clamped(
    const float q1[4], const float q2[4], float t, float maxStepRad, float outQ[4]) {
    float x1 = q1[0], y1 = q1[1], z1 = q1[2], w1 = q1[3];
    float x2 = q2[0], y2 = q2[1], z2 = q2[2], w2 = q2[3];

    float n1 = std::sqrt(x1 * x1 + y1 * y1 + z1 * z1 + w1 * w1);
    float n2 = std::sqrt(x2 * x2 + y2 * y2 + z2 * z2 + w2 * w2);
    if (n1 < 0.9f || n1 > 1.1f || n2 < 0.9f || n2 > 1.1f) return false;

    x1 /= n1; y1 /= n1; z1 /= n1; w1 /= n1;
    x2 /= n2; y2 /= n2; z2 /= n2; w2 /= n2;

    float dot = x1 * x2 + y1 * y2 + z1 * z2 + w1 * w2;
    if (dot < 0.0f) { x2 = -x2; y2 = -y2; z2 = -z2; w2 = -w2; dot = -dot; }
    if (dot > 1.0f) dot = 1.0f;
    if (dot < -1.0f) dot = -1.0f;

    float theta = std::acos(dot);
    if (theta < 1e-4f) {
        outQ[0] = x2; outQ[1] = y2; outQ[2] = z2; outQ[3] = w2;
        return true;
    }

    float effT = (t < 0.02f) ? 0.02f : (t > 1.0f ? 1.0f : t);
    if (maxStepRad > 0.0f && theta * effT > maxStepRad) effT = maxStepRad / theta;

    float sinTheta = std::sin(theta);
    float s1 = std::sin((1.0f - effT) * theta) / sinTheta;
    float s2 = std::sin(effT * theta) / sinTheta;

    float rx = s1 * x1 + s2 * x2;
    float ry = s1 * y1 + s2 * y2;
    float rz = s1 * z1 + s2 * z2;
    float rw = s1 * w1 + s2 * w2;
    float rn = std::sqrt(rx * rx + ry * ry + rz * rz + rw * rw);
    if (rn < 1e-6f || !std::isfinite(rn)) return false;

    outQ[0] = rx / rn; outQ[1] = ry / rn; outQ[2] = rz / rn; outQ[3] = rw / rn;
    return true;
}
