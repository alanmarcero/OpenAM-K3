// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/Ssm2044Filter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace k3 {

// Circuit-level replication of the K3 / K3m 7-Mode Stereo MN3009 BBD Chorus & Ensemble stage.
// Matches the exact 7 firmware chorus LFO/gate modes verified in 6P-16 Timer 0 ISR (0x4BDC..0x4CDF):
//   0: Off (bypass)
//   1: Chorus 1 — Slow gentle stereo BBD sweep (~0.45 Hz triangle, full depth)
//   2: Chorus 2 — Medium rich stereo BBD sweep (~0.90 Hz triangle, full depth)
//   3: Chorus 3 — Dual-LFO Ensemble (0.90x 0.45 Hz + 0.10x 4.5 Hz shimmer)
//   4: Chorus 4 — Fast rotary / vibrato chorus (~4.5 Hz triangle, half depth)
//   5: Chorus 5 — Spatial stereo doubler A (short fixed BBD delay, wide phase matrix)
//   6: Chorus 6 — Spatial stereo doubler B (long fixed BBD delay, wide phase matrix)
//   7: Chorus 7 — Wide stereo split / cross-phase spatial expander
class K3BbdChorus {
public:
    static constexpr int kStages = 128; // MN3009 256 half-stages with 2-phase clock => delay = 128 / f_CP

    K3BbdChorus() { reset(); }

    void setSampleRate(double sr) noexcept {
        sampleRate_ = std::max(8000.0, sr);
        osFactor_ = detail::oversampleFactor(sampleRate_);
        osSampleRate_ = sampleRate_ * double(osFactor_);
        invSampleRate_ = 1.0 / sampleRate_;
        invOsSampleRate_ = 1.0 / osSampleRate_;
        rectAlpha_ = 1.0 - std::exp(-1.0 / (0.030 * sampleRate_));
        cvSmoothAlpha_ = 1.0 - std::exp(-1.0 / (0.0045 * sampleRate_));
        preLp_.setLowPass(14500.0, 0.7071, osSampleRate_);
        for (int i = 0; i < 2; ++i) {
            line_[i].reconLp.setLowPass(14000.0, 0.72, osSampleRate_);
            line_[i].dcHp.setFixedCutoff(32.0, sampleRate_);
        }
        reset();
    }

    void reset() noexcept {
        clearAudioState();
        lfoSlowPhase_ = 0.0;
        lfoFastPhase_ = 0.25;
        modSmooth_ = 0.5;
        mixSmooth_ = 0.0;
    }

    void clearAudioState() noexcept {
        for (int i = 0; i < 2; ++i) {
            line_[i].buckets.fill(0.0f);
            line_[i].idx = 0;
            line_[i].clockPhase = 0.0;
            line_[i].curOut = 0.0;
            line_[i].expEnv = kIdleFloor;
            line_[i].reconLp.reset();
            line_[i].downsampler.reset();
            line_[i].dcHp.reset();
        }
        preLp_.reset();
        upsampler_.reset();
        compEnv_ = kIdleFloor;
        lastBbdIn_ = 0.0;
        dirty_ = false;
    }

    // Standalone 7-mode processing (mode = 0..7)
    inline void processMode(double dryMono, int mode, double& outL, double& outR) noexcept {
        const int m = std::clamp(mode, 0, 7);
        double modTarget = 0.5;
        bool enabled = (m > 0);
        bool wideSplit = (m == 7);

        // Advance internal LFOs matching 6P-16 333.33 Hz Timer 0 increments (0x0113, 0x0226, 0x0AC0 / 65536 * 2)
        const double slowHz = (m == 2) ? 0.901 : 0.4505;
        lfoSlowPhase_ += slowHz * invSampleRate_;
        if (lfoSlowPhase_ >= 1.0) lfoSlowPhase_ -= 1.0;
        lfoFastPhase_ += 4.505 * invSampleRate_;
        if (lfoFastPhase_ >= 1.0) lfoFastPhase_ -= 1.0;

        const double triSlow = (lfoSlowPhase_ < 0.5) ? (2.0 * lfoSlowPhase_) : (2.0 - 2.0 * lfoSlowPhase_);
        const double triFast = (lfoFastPhase_ < 0.5) ? (2.0 * lfoFastPhase_) : (2.0 - 2.0 * lfoFastPhase_);

        switch (m) {
            case 0: modTarget = 0.0; break;
            case 1:
            case 2: modTarget = triSlow; break;
            case 3: modTarget = std::clamp(0.88 * triSlow + 0.12 * triFast, 0.0, 1.0); break;
            case 4: modTarget = 0.25 + 0.50 * triFast; break;
            case 5: modTarget = 1.0; break;
            case 6: modTarget = 0.0; break;
            case 7: modTarget = 0.15 + 0.15 * triSlow; break;
        }
        processInternal(dryMono, enabled, wideSplit, modTarget, outL, outR);
    }

    // Hardware 8031 DAC S&H CV-driven processing:
    //   gateOff01: 1.0 when 0x892F == 0xFF (Chorus Off), 0.0 when active
    //   split01:   1.0 when 0x8931 == 0xFF (Chorus 7 wide split), 0.0 otherwise
    //   modCv01:   0.0..1.0 from 0x894D..0x894E (updated by 8031 Timer 0 ISR @ 333.33 Hz)
    inline void processHardwareCv(double dryMono, bool enabled, bool wideSplit,
                                  double modCv01, double& outL, double& outR) noexcept {
        processInternal(dryMono, enabled, wideSplit, std::clamp(modCv01, 0.0, 1.0), outL, outR);
    }

private:
    static constexpr double kVref = 0.25;
    static constexpr double kIdleFloor = 0.09;

    struct Biquad {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;

        void setLowPass(double fcHz, double q, double sr) noexcept {
            const double fc = std::clamp(fcHz, 20.0, sr * 0.46);
            const double k = std::tan(detail::kPi * fc / sr);
            const double k2 = k * k;
            const double kOverQ = k / q;
            const double norm = 1.0 / (1.0 + kOverQ + k2);
            b0 = k2 * norm;
            b1 = 2.0 * b0;
            b2 = b0;
            a1 = 2.0 * (k2 - 1.0) * norm;
            a2 = (1.0 - kOverQ + k2) * norm;
        }

        void reset() noexcept { z1 = z2 = 0.0; }

        inline double process(double x) noexcept {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            if (std::abs(z1) < 1e-24) z1 = 0.0;
            if (std::abs(z2) < 1e-24) z2 = 0.0;
            return y;
        }
    };

    struct Mn3009Line {
        std::array<float, kStages> buckets{};
        int idx = 0;
        double clockPhase = 0.0;
        double curOut = 0.0;
        double expEnv = kIdleFloor;
        Biquad reconLp;
        detail::HalfbandCascade downsampler;
        OtaHighPassFilter dcHp;
    };

    static inline double stepMn3009Line(Mn3009Line& b, double prevIn, double curIn,
                                        double inc, double invInc) noexcept {
        double nextPhase = b.clockPhase + inc;
        if (nextPhase < 1.0) {
            b.clockPhase = nextPhase;
            return b.curOut;
        }
        double tCursor = 0.0;
        double acc = 0.0;
        double curVal = b.curOut;
        while (nextPhase >= 1.0) {
            nextPhase -= 1.0;
            const double tEdge = std::clamp(1.0 - nextPhase * invInc, tCursor, 1.0);
            acc += curVal * (tEdge - tCursor);
            tCursor = tEdge;

            const double sampled = prevIn + tEdge * (curIn - prevIn);
            const double sc = std::clamp(sampled, -4.5, 4.5);
            const double sClip = sc - 0.012 * sc * sc * sc;
            const double popped = double(b.buckets[b.idx]);
            curVal = 0.996 * popped + 0.004 * curVal;

            b.buckets[b.idx] = float(sClip);
            b.idx = (b.idx + 1) & (kStages - 1);
        }
        acc += curVal * (1.0 - tCursor);
        b.curOut = curVal;
        b.clockPhase = nextPhase;
        return acc;
    }

    inline void processInternal(double dryMono, bool enabled, bool wideSplit,
                                double modTarget01, double& outL, double& outR) noexcept {
        const double targetMix = enabled ? 1.0 : 0.0;
        mixSmooth_ += (targetMix - mixSmooth_) * cvSmoothAlpha_;

        if (!enabled && mixSmooth_ < 1e-4) {
            if (dirty_) clearAudioState();
            outL = dryMono;
            outR = dryMono;
            return;
        }
        dirty_ = true;
        modSmooth_ += (modTarget01 - modSmooth_) * cvSmoothAlpha_;

        // NE571 2:1 compressor
        const double compGain = std::clamp(kVref / std::max(kIdleFloor, compEnv_), 0.30, 2.5);
        const double compSig = detail::fastTanh(dryMono * compGain * 0.55) * (1.0 / 0.55);
        compEnv_ += (std::abs(compSig) - compEnv_) * rectAlpha_;
        if (compEnv_ < 1e-24) compEnv_ = 0.0;

        // Complementary stereo MN3009 clock sweep: tau ranges 1.65 ms .. 4.35 ms (clock ~29.4 kHz .. 77.5 kHz)
        const double mL = modSmooth_;
        const double mR = 1.0 - modSmooth_;
        const double tauLMs = 1.65 + 2.70 * mL;
        const double tauRMs = 1.72 + 2.70 * mR;
        const double clkL = std::clamp(128000.0 / tauLMs, 24000.0, 140000.0);
        const double clkR = std::clamp(128000.0 / tauRMs, 24000.0, 140000.0);
        const double inc[2] = {clkL * invOsSampleRate_, clkR * invOsSampleRate_};
        const double invInc[2] = {1.0 / inc[0], 1.0 / inc[1]};

        double subIn[4]{};
        upsampler_.upsample(compSig, osFactor_, subIn);

        double lineSub[2][4]{};
        for (int sub = 0; sub < osFactor_; ++sub) {
            const double bbdIn = preLp_.process(subIn[sub]);
            const double prevIn = lastBbdIn_;
            lastBbdIn_ = bbdIn;
            for (int i = 0; i < 2; ++i) {
                const double box = stepMn3009Line(line_[i], prevIn, bbdIn, inc[i], invInc[i]);
                lineSub[i][sub] = line_[i].reconLp.process(box);
            }
        }

        double wet[2]{};
        for (int i = 0; i < 2; ++i) {
            const double ds = line_[i].downsampler.downsample(lineSub[i], osFactor_);
            const double hp = line_[i].dcHp.processFixed(ds);
            line_[i].expEnv += (std::abs(hp) - line_[i].expEnv) * rectAlpha_;
            if (line_[i].expEnv < 1e-24) line_[i].expEnv = 0.0;
            const double expGain = std::clamp(std::max(kIdleFloor, line_[i].expEnv) / kVref, 0.30, 3.0);
            wet[i] = hp * expGain;
        }

        // Authentic K3 stereo output matrix:
        // Modes 1..6 sum dry + anti-phase/quadrature dual BBD lines; Mode 7 (wideSplit) hard-splits Dry vs Wet/Phase!
        double chL = 0.0, chR = 0.0;
        if (wideSplit) {
            chL = 0.78 * dryMono + 0.58 * wet[0] - 0.22 * wet[1];
            chR = 0.78 * dryMono - 0.58 * wet[1] + 0.22 * wet[0];
        } else {
            chL = 0.74 * dryMono + 0.62 * wet[0];
            chR = 0.74 * dryMono + 0.62 * wet[1];
        }

        outL = dryMono + mixSmooth_ * (chL - dryMono);
        outR = dryMono + mixSmooth_ * (chR - dryMono);
    }

    double sampleRate_ = 48000.0;
    int osFactor_ = 4;
    double osSampleRate_ = 192000.0;
    double invSampleRate_ = 1.0 / 48000.0;
    double invOsSampleRate_ = 1.0 / 192000.0;
    double rectAlpha_ = 0.0007;
    double cvSmoothAlpha_ = 0.005;
    double compEnv_ = kIdleFloor;
    double lastBbdIn_ = 0.0;
    double lfoSlowPhase_ = 0.0;
    double lfoFastPhase_ = 0.25;
    double modSmooth_ = 0.5;
    double mixSmooth_ = 0.0;
    bool dirty_ = false;

    Biquad preLp_;
    detail::HalfbandCascade upsampler_;
    std::array<Mn3009Line, 2> line_{};
};

} // namespace k3
