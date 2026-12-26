// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace k3 {

namespace detail {
inline constexpr double kPi = 3.14159265358979323846;

inline double fastTanh(double x) noexcept {
    if (x >= 18.0) return 1.0;
    if (x <= -18.0) return -1.0;
    if (std::abs(x) <= 2.5) {
        const double x2 = x * x;
        return x * (135135.0 + x2 * (17325.0 + x2 * (378.0 + x2)))
                 / (135135.0 + x2 * (62370.0 + x2 * (3150.0 + 28.0 * x2)));
    }
    return std::tanh(x);
}

inline int oversampleFactor(double sr) noexcept {
    if (sr < 60000.0) return 4;
    if (sr < 120000.0) return 2;
    return 1;
}

template <size_t N>
struct PolyphaseHalfband {
    std::array<double, N> s0{};
    std::array<double, N> s1{};

    void reset() noexcept {
        s0.fill(0.0);
        s1.fill(0.0);
    }

    void bleed(double coeff) noexcept {
        auto decay = [coeff](double& x) noexcept {
            x *= coeff;
            if (std::abs(x) < 1e-20) x = 0.0;
        };
        for (size_t i = 0; i < N; ++i) {
            decay(s0[i]);
            decay(s1[i]);
        }
    }

    inline void upsample(double x, const std::array<double, N>& a0,
                         const std::array<double, N>& a1,
                         double& out0, double& out1) noexcept {
        out0 = runBranch(a0, s0, x);
        out1 = runBranch(a1, s1, x);
    }

    inline double downsample(double in0, double in1,
                             const std::array<double, N>& a0,
                             const std::array<double, N>& a1) noexcept {
        return 0.5 * (runBranch(a0, s0, in1) + runBranch(a1, s1, in0));
    }

private:
    static inline double runBranch(const std::array<double, N>& a,
                                   std::array<double, N>& s, double x) noexcept {
        for (size_t i = 0; i < N; ++i) {
            const double y = a[i] * x + s[i];
            double next = x - a[i] * y;
            if (std::abs(next) < 1e-24) next = 0.0;
            s[i] = next;
            x = y;
        }
        return x;
    }
};

struct HalfbandCascade {
    static constexpr std::array<double, 4> kS1A0 = {
        0.0358327884310621, 0.2720401433964575, 0.5720571972357003, 0.8271247619973240
    };
    static constexpr std::array<double, 4> kS1A1 = {
        0.1340901419430668, 0.4243248712718685, 0.7062921421386398, 0.9415030941737562
    };
    static constexpr std::array<double, 2> kS2A0 = {
        0.0424547098652678, 0.3933198931903305
    };
    static constexpr std::array<double, 2> kS2A1 = {
        0.1707398504974998, 0.7457135887202364
    };

    PolyphaseHalfband<4> stg1;
    PolyphaseHalfband<2> stg2;

    void reset() noexcept {
        stg1.reset();
        stg2.reset();
    }

    void bleed(double coeff) noexcept {
        stg1.bleed(coeff);
        stg2.bleed(coeff);
    }

    inline void upsample(double x, int osFactor, double out[4]) noexcept {
        if (osFactor == 4) {
            double m0 = 0.0, m1 = 0.0;
            stg1.upsample(x, kS1A0, kS1A1, m0, m1);
            stg2.upsample(m0, kS2A0, kS2A1, out[0], out[1]);
            stg2.upsample(m1, kS2A0, kS2A1, out[2], out[3]);
            return;
        }
        if (osFactor == 2) {
            stg1.upsample(x, kS1A0, kS1A1, out[0], out[1]);
            return;
        }
        out[0] = x;
    }

    inline double downsample(const double in[4], int osFactor) noexcept {
        if (osFactor == 4) {
            const double m0 = stg2.downsample(in[0], in[1], kS2A0, kS2A1);
            const double m1 = stg2.downsample(in[2], in[3], kS2A0, kS2A1);
            return stg1.downsample(m0, m1, kS1A0, kS1A1);
        }
        if (osFactor == 2) {
            return stg1.downsample(in[0], in[1], kS1A0, kS1A1);
        }
        return in[0];
    }
};
} // namespace detail

// Circuit-level model of the SSM2044 (US Patent 4,404,529, D. Rossum)
// 4-pole 24 dB/oct differential current-mirror active-capacitor VCF.
// Solved via time-varying-exact Trapezoidal Integration + 4-iteration Newton-Raphson
// implicit solver with closed-form sparse 4x4 Jacobian.
class Ssm2044Filter {
public:
    void setSampleRate(double sr) noexcept {
        sampleRate_ = std::max(8000.0, sr);
        osFactor_ = detail::oversampleFactor(sampleRate_);
        osRate_ = sampleRate_ * double(osFactor_);
        invOsPi_ = detail::kPi / osRate_;
        idleDecayCoeff_ = std::exp(-1.0 / (0.0026 * sampleRate_));
        reset();
    }

    void setChipFingerprint(double dcMismatch, double qTrim) noexcept {
        dcMismatch_ = std::clamp(dcMismatch, -0.015, 0.015);
        tanhDc_ = detail::fastTanh(dcMismatch_);
        qTrim_ = std::clamp(qTrim, 0.990, 1.010);
    }

    void reset() noexcept {
        v1_ = v2_ = v3_ = v4_ = 0.0;
        d1_ = d2_ = d3_ = d4_ = 0.0;
        up_.reset();
        dn_.reset();
    }

    int oversampleFactor() const noexcept { return osFactor_; }

    inline double process(double input, double cutoffHz, double k) noexcept {
        double subIn[4]{};
        up_.upsample(input, osFactor_, subIn);
        return processOversampled(subIn, cutoffHz, k);
    }

    inline double processOversampled(const double subIn[4], double cutoffHz, double k) noexcept {
        const double kEff = std::max(0.0, k * qTrim_);
        const double qTrimFreq = (kEff > 4.0) ? (1.0 + 0.0111 * (kEff - 4.0)) : 1.0;
        const double fc = std::clamp(cutoffHz * qTrimFreq, 12.0, osRate_ * 0.42);
        const double x = fc * invOsPi_;
        const double g = (x < 0.35) ? fastTanSmall(x) : std::tan(std::min(x, 1.48));

        double subOut[4]{};
        for (int sub = 0; sub < osFactor_; ++sub) {
            subOut[sub] = stepSubSample(subIn[sub], g, kEff);
        }
        return dn_.downsample(subOut, osFactor_);
    }

    inline void decayIdle() noexcept {
        auto bleed = [coeff = idleDecayCoeff_](double& x) noexcept {
            x *= coeff;
            if (std::abs(x) < 1e-20) x = 0.0;
        };
        bleed(v1_); bleed(v2_); bleed(v3_); bleed(v4_);
        bleed(d1_); bleed(d2_); bleed(d3_); bleed(d4_);
        up_.bleed(idleDecayCoeff_);
        dn_.bleed(idleDecayCoeff_);
    }

private:
    static constexpr inline double fastTanSmall(double x) noexcept {
        const double x2 = x * x;
        return x * (15.0 - x2) / (15.0 - 6.0 * x2);
    }

    inline double stepSubSample(double u, double g, double k) noexcept {
        constexpr double kDrive = 0.35;
        constexpr double kInvDrive = 1.0 / kDrive;
        constexpr double kQScale = 0.25;
        constexpr double kInvQScale = 1.0 / kQScale;
        constexpr double kStageScale = 2.4;
        constexpr double kInvStageScale = 1.0 / kStageScale;

        const double inSat = detail::fastTanh(u * kDrive + dcMismatch_) - tanhDc_;
        const double s1 = v1_ + g * d1_;
        const double s2 = v2_ + g * d2_;
        const double s3 = v3_ + g * d3_;
        const double s4 = v4_ + g * d4_;

        double v1 = v1_, v2 = v2_, v3 = v3_, v4 = v4_;
        double tfb = 0.0, tv1 = 0.0, tv2 = 0.0, tv3 = 0.0, tv4 = 0.0;

        for (int iter = 0; iter < 4; ++iter) {
            const double qRaw = detail::fastTanh(v4 * kInvQScale);
            double tq = k * kQScale * qRaw;
            const double dq = k * (1.0 - qRaw * qRaw);
            tfb = inSat - tq;

            const double s1t = detail::fastTanh(v1 * kInvStageScale);
            const double s2t = detail::fastTanh(v2 * kInvStageScale);
            const double s3t = detail::fastTanh(v3 * kInvStageScale);
            const double s4t = detail::fastTanh(v4 * kInvStageScale);
            tv1 = kStageScale * s1t;
            tv2 = kStageScale * s2t;
            tv3 = kStageScale * s3t;
            tv4 = kStageScale * s4t;

            const double j1 = 1.0 - s1t * s1t;
            const double j2 = 1.0 - s2t * s2t;
            const double j3 = 1.0 - s3t * s3t;
            const double j4 = 1.0 - s4t * s4t;

            const double r1 = v1 - s1 - g * (tfb - tv1);
            const double r2 = v2 - s2 - g * (tv1 - tv2);
            const double r3 = v3 - s3 - g * (tv2 - tv3);
            const double r4 = v4 - s4 - g * (tv3 - tv4);

            const double c1 = g * j1;
            const double c2 = g * j2;
            const double c3 = g * j3;
            const double c4 = g * j4;
            const double b  = g * dq;

            const double invA1 = 1.0 / (1.0 + c1);
            const double p1 = -r1 * invA1;
            const double q1 = -b  * invA1;

            const double invA2 = 1.0 / (1.0 + c2);
            const double p2 = (-r2 + c1 * p1) * invA2;
            const double q2 = (c1 * q1) * invA2;

            const double invA3 = 1.0 / (1.0 + c3);
            const double p3 = (-r3 + c2 * p2) * invA3;
            const double q3 = (c2 * q2) * invA3;

            const double denom = (1.0 + c4) - c3 * q3;
            const double dv4 = (-r4 + c3 * p3) / (denom > 1e-12 ? denom : 1e-12);
            const double dv1 = p1 + q1 * dv4;
            const double dv2 = p2 + q2 * dv4;
            const double dv3 = p3 + q3 * dv4;

            v1 += dv1; v2 += dv2; v3 += dv3; v4 += dv4;

            if (std::abs(dv4) < 1e-8 && std::abs(dv1) < 1e-8) {
                tq += dq * dv4;
                tfb = inSat - tq;
                tv1 += j1 * dv1; tv2 += j2 * dv2; tv3 += j3 * dv3; tv4 += j4 * dv4;
                break;
            }
            if (iter == 3) {
                tq = k * kQScale * detail::fastTanh(v4 * kInvQScale);
                tfb = inSat - tq;
                tv1 = kStageScale * detail::fastTanh(v1 * kInvStageScale);
                tv2 = kStageScale * detail::fastTanh(v2 * kInvStageScale);
                tv3 = kStageScale * detail::fastTanh(v3 * kInvStageScale);
                tv4 = kStageScale * detail::fastTanh(v4 * kInvStageScale);
                break;
            }
        }

        d1_ = tfb - tv1;
        d2_ = tv1 - tv2;
        d3_ = tv2 - tv3;
        d4_ = tv3 - tv4;
        v1_ = v1; v2_ = v2; v3_ = v3; v4_ = v4;

        return v4 * kInvDrive;
    }

    double sampleRate_ = 48000.0;
    int osFactor_ = 4;
    double osRate_ = 192000.0;
    double invOsPi_ = detail::kPi / 192000.0;
    double idleDecayCoeff_ = 0.992019196561;
    double dcMismatch_ = 0.006;
    double tanhDc_ = detail::fastTanh(0.006);
    double qTrim_ = 1.0;
    double v1_ = 0.0, v2_ = 0.0, v3_ = 0.0, v4_ = 0.0;
    double d1_ = 0.0, d2_ = 0.0, d3_ = 0.0, d4_ = 0.0;
    detail::HalfbandCascade up_;
    detail::HalfbandCascade dn_;
};

// Circuit-level model of the ROHM BA6110 OTA (with internal linearizing diodes on Pin 5).
struct Ba6110Ota {
    static inline double processVca(double vIn, double controlGain) noexcept {
        const double x = vIn * 0.55;
        const double x2 = x * x;
        const double t = 0.18 * x2 * x2;
        if (t < 0.012) {
            return vIn * (1.0 - 0.25 * t + 0.15625 * t * t) * controlGain;
        }
        const double sat = x / std::sqrt(std::sqrt(1.0 + t));
        return sat * (1.0 / 0.55) * controlGain;
    }
};

// Zero-Delay-Feedback (TPT) 1-pole OTA High-Pass Filter (K3 Low-Cut stage + DC blocker).
class OtaHighPassFilter {
public:
    void reset() noexcept { s_ = 0.0; }

    void setFixedCutoff(double cutoffHz, double sr) noexcept {
        const double fc = std::clamp(cutoffHz, 0.1, sr * 0.42);
        const double g = std::tan(detail::kPi * fc / sr);
        fixedG_ = g / (1.0 + g);
    }

    inline double processFixed(double x) noexcept {
        const double v = (x - s_) * fixedG_;
        const double lp = v + s_;
        s_ = lp + v;
        if (std::abs(s_) < 1e-24) s_ = 0.0;
        return x - lp;
    }

    inline double process(double x, double cutoffHz, double sr) noexcept {
        if (cutoffHz <= 6.0) {
            s_ *= 0.995;
            if (std::abs(s_) < 1e-24) s_ = 0.0;
            return x;
        }
        if (std::abs(cutoffHz - lastCutoff_) > 0.05 || std::abs(sr - lastSr_) > 0.5) {
            lastCutoff_ = cutoffHz;
            lastSr_ = sr;
            const double fc = std::clamp(cutoffHz, 1.0, sr * 0.42);
            const double g = std::tan(detail::kPi * fc / sr);
            cachedG_ = g / (1.0 + g);
        }
        const double v = (x - s_) * cachedG_;
        const double lp = v + s_;
        s_ = lp + v;
        if (std::abs(s_) < 1e-24) s_ = 0.0;
        return x - lp;
    }

private:
    double s_ = 0.0;
    double fixedG_ = 0.001;
    double cachedG_ = 0.001;
    double lastCutoff_ = -1.0;
    double lastSr_ = -1.0;
};

} // namespace k3
