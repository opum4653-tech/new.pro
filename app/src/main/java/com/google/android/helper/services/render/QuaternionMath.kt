package com.google.android.helper.services.render

import kotlin.math.acos
import kotlin.math.sin
import kotlin.math.sqrt

object QuaternionMath {
    fun worldToScreen(
        m: FloatArray,
        wx: Float, wy: Float, wz: Float,
        screenW: Int, screenH: Int,
        outXY: FloatArray
    ): Boolean {
        val w = m[3] * wx + m[7] * wy + m[11] * wz + m[15]
        if (w < 0.01f || !w.isFinite()) return false

        val x = m[0] * wx + m[4] * wy + m[8]  * wz + m[12]
        val y = m[1] * wx + m[5] * wy + m[9]  * wz + m[13]

        val sx = (screenW * 0.5f) * (1.0f + x / w)
        val sy = (screenH * 0.5f) * (1.0f - y / w)
        if (!sx.isFinite() || !sy.isFinite()) return false

        outXY[0] = sx
        outXY[1] = sy
        return true
    }

    fun getCameraPosition(m: FloatArray, outPos: FloatArray): Boolean {
        val a11 = m[0]; val a12 = m[4]; val a13 = m[8];  val b1 = -m[12]
        val a21 = m[1]; val a22 = m[5]; val a23 = m[9];  val b2 = -m[13]
        val a31 = m[3]; val a32 = m[7]; val a33 = m[11]; val b3 = -m[15]

        val det = a11 * (a22 * a33 - a23 * a32) -
                a12 * (a21 * a33 - a23 * a31) +
                a13 * (a21 * a32 - a22 * a31)
        if (kotlin.math.abs(det) < 1e-4f || !det.isFinite()) return false
        val inv = 1.0f / det

        val cx = (b1 * (a22 * a33 - a23 * a32) - a12 * (b2 * a33 - a23 * b3) + a13 * (b2 * a32 - a22 * b3)) * inv
        val cy = (a11 * (b2 * a33 - a23 * b3) - b1 * (a21 * a33 - a23 * a31) + a13 * (a21 * b3 - b2 * a31)) * inv
        val cz = (a11 * (a22 * b3 - b2 * a32) - a12 * (a21 * b3 - b2 * a31) + b1 * (a21 * a32 - a22 * a31)) * inv
        if (!cx.isFinite() || !cy.isFinite() || !cz.isFinite()) return false

        outPos[0] = cx
        outPos[1] = cy
        outPos[2] = cz
        return true
    }

    fun lookRotation(dx: Float, dy: Float, dz: Float, outQ: FloatArray): Boolean {
        val lenSq = dx * dx + dy * dy + dz * dz
        if (lenSq < 1e-8f) return false
        val invLen = (1.0 / sqrt(lenSq.toDouble())).toFloat()
        val fx = dx * invLen
        val fy = dy * invLen
        val fz = dz * invLen

        var rx = fz
        val ry = 0f
        var rz = -fx
        val rLenSq = rx * rx + rz * rz
        if (rLenSq < 1e-8f) {
            rx = 1f
            rz = 0f
        } else {
            val rInv = (1.0 / sqrt(rLenSq.toDouble())).toFloat()
            rx *= rInv
            rz *= rInv
        }

        val ux = fy * rz - fz * ry
        val uy = fz * rx - fx * rz
        val uz = fx * ry - fy * rx

        val m00 = rx; val m01 = ux; val m02 = fx
        val m10 = ry; val m11 = uy; val m12 = fy
        val m20 = rz; val m21 = uz; val m22 = fz

        val trace = m00 + m11 + m22
        val qx: Float
        val qy: Float
        val qz: Float
        val qw: Float
        if (trace > 0f) {
            val s = sqrt((trace + 1f).toDouble()).toFloat() * 2f
            qw = 0.25f * s
            qx = (m21 - m12) / s
            qy = (m02 - m20) / s
            qz = (m10 - m01) / s
        } else if (m00 > m11 && m00 > m22) {
            val s = sqrt((1f + m00 - m11 - m22).toDouble()).toFloat() * 2f
            qw = (m21 - m12) / s
            qx = 0.25f * s
            qy = (m01 + m10) / s
            qz = (m02 + m20) / s
        } else if (m11 > m22) {
            val s = sqrt((1f + m11 - m00 - m22).toDouble()).toFloat() * 2f
            qw = (m02 - m20) / s
            qx = (m01 + m10) / s
            qy = 0.25f * s
            qz = (m12 + m21) / s
        } else {
            val s = sqrt((1f + m22 - m00 - m11).toDouble()).toFloat() * 2f
            qw = (m10 - m01) / s
            qx = (m02 + m20) / s
            qy = (m12 + m21) / s
            qz = 0.25f * s
        }

        val norm = sqrt((qx * qx + qy * qy + qz * qz + qw * qw).toDouble()).toFloat()
        if (norm < 1e-6f || !norm.isFinite()) return false
        outQ[0] = qx / norm
        outQ[1] = qy / norm
        outQ[2] = qz / norm
        outQ[3] = qw / norm
        return true
    }

    fun slerpClamped(
        q1: FloatArray, q2: FloatArray,
        t: Float, maxStepRad: Float, outQ: FloatArray
    ): Boolean {
        var x1 = q1[0]; var y1 = q1[1]; var z1 = q1[2]; var w1 = q1[3]
        var x2 = q2[0]; var y2 = q2[1]; var z2 = q2[2]; var w2 = q2[3]

        val n1 = sqrt((x1 * x1 + y1 * y1 + z1 * z1 + w1 * w1).toDouble()).toFloat()
        val n2 = sqrt((x2 * x2 + y2 * y2 + z2 * z2 + w2 * w2).toDouble()).toFloat()
        if (n1 < 0.9f || n1 > 1.1f || n2 < 0.9f || n2 > 1.1f) return false

        x1 /= n1; y1 /= n1; z1 /= n1; w1 /= n1
        x2 /= n2; y2 /= n2; z2 /= n2; w2 /= n2

        var dot = x1 * x2 + y1 * y2 + z1 * z2 + w1 * w2
        if (dot < 0f) {
            x2 = -x2; y2 = -y2; z2 = -z2; w2 = -w2
            dot = -dot
        }
        dot = dot.coerceIn(-1f, 1f)

        val theta = acos(dot.toDouble()).toFloat()
        if (theta < 1e-4f) {
            outQ[0] = x2; outQ[1] = y2; outQ[2] = z2; outQ[3] = w2
            return true
        }

        var effT = t.coerceIn(0.02f, 1.0f)
        if (maxStepRad > 0f && theta * effT > maxStepRad) {
            effT = maxStepRad / theta
        }

        val sinTheta = sin(theta.toDouble()).toFloat()
        val s1 = sin(((1f - effT) * theta).toDouble()).toFloat() / sinTheta
        val s2 = sin((effT * theta).toDouble()).toFloat() / sinTheta

        val rx = s1 * x1 + s2 * x2
        val ry = s1 * y1 + s2 * y2
        val rz = s1 * z1 + s2 * z2
        val rw = s1 * w1 + s2 * w2
        val rn = sqrt((rx * rx + ry * ry + rz * rz + rw * rw).toDouble()).toFloat()
        if (rn < 1e-6f || !rn.isFinite()) return false

        outQ[0] = rx / rn
        outQ[1] = ry / rn
        outQ[2] = rz / rn
        outQ[3] = rw / rn
        return true
    }
}
