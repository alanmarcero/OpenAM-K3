// SPDX-License-Identifier: MPL-2.0
#include "dsp/K3StandaloneEngine.h"

#include <algorithm>
#include <cmath>

namespace k3 {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;
constexpr int kMipMaxHarm[K3StandaloneEngine::kNumMips] = {128, 64, 32, 16, 8, 4};

// Envelope time mapping (0..31) matching 1986 K3 3 ms tick ADSR curves (1.5 ms .. 14.5 s).
double attackIncrementFor(uint8_t param0to31, double sr) noexcept {
    const double norm = double(std::min<uint8_t>(param0to31, 31u)) / 31.0;
    const double timeSec = 0.0016 * std::pow(7200.0, norm); // 1.6 ms .. 11.5 s
    return 1.0 / std::max(1.0, timeSec * sr);
}

double decayReleaseCoeffFor(uint8_t param0to31, double sr) noexcept {
    const double norm = double(std::min<uint8_t>(param0to31, 31u)) / 31.0;
    const double timeSec = 0.0035 * std::pow(4100.0, norm); // 3.5 ms .. 14.3 s
    return 1.0 - std::exp(-4.6 / std::max(1.0, timeSec * sr));
}

// LFO frequency (0..99): ~0.12 Hz .. 28.0 Hz exponential matching 6P-16 0x7E00 table.
double lfoHzFor(uint8_t speed0to99) noexcept {
    const double norm = double(std::min<uint8_t>(speed0to99, 99u)) / 99.0;
    return 0.14 * std::pow(190.0, norm);
}

// Delay / Auto-Bend time (0..31): ~4 ms .. 4.2 s matching 6P-16 0x7F00 table.
double delayRateFor(uint8_t delay0to31, double sr) noexcept {
    if (delay0to31 == 0u)
        return 1.0;
    const double norm = double(std::min<uint8_t>(delay0to31, 31u)) / 31.0;
    const double sec = 0.008 * std::pow(520.0, norm);
    return 1.0 / std::max(1.0, sec * sr);
}

} // namespace

double K3StandaloneEngine::AdsrState::step(double atkInc, double decCoeff, double susLevel, double relCoeff) noexcept {
    switch (stage) {
        case EnvStage::Idle:
            level = 0.0;
            return 0.0;
        case EnvStage::Attack:
            level += atkInc;
            if (level >= 1.0) {
                level = 1.0;
                stage = EnvStage::Decay;
            }
            return level;
        case EnvStage::Decay:
            level += (susLevel - level) * decCoeff;
            if (std::abs(level - susLevel) < 1e-4) {
                level = susLevel;
                stage = (susLevel <= 1e-5) ? EnvStage::Idle : EnvStage::Sustain;
            }
            return level;
        case EnvStage::Sustain:
            level += (susLevel - level) * 0.008;
            return level;
        case EnvStage::Release:
            level += (0.0 - level) * relCoeff;
            if (level < 1.5e-4) {
                level = 0.0;
                stage = EnvStage::Idle;
            }
            return level;
    }
    return 0.0;
}

K3StandaloneEngine::K3StandaloneEngine() {
    buildCleanRoomWaveTables();
    rebuildAdditiveWaveMips();
    prepare(48000.0);
    setVintageDrift(0.25f);
}

void K3StandaloneEngine::prepare(double sampleRate) {
    sampleRate_ = std::clamp(sampleRate, 8000.0, 384000.0);
    invSampleRate_ = 1.0 / sampleRate_;
    for (auto& v : voices_)
        v.vcf.setSampleRate(sampleRate_);
    busHpf_.reset();
    dcBlockerL_.setFixedCutoff(16.0, sampleRate_);
    dcBlockerR_.setFixedCutoff(16.0, sampleRate_);
    dcBlockerL_.reset();
    dcBlockerR_.reset();
    bbdChorus_.setSampleRate(sampleRate_);
}

void K3StandaloneEngine::reset() {
    for (auto& v : voices_) {
        v.active = false;
        v.keyHeld = false;
        v.sustained = false;
        v.vcaEnv.reset();
        v.vcfEnv.reset();
        v.vcf.reset();
        v.autoBendEnv = 0.0;
    }
    lfoPhase_ = 0.0;
    lfoDelayEnv_ = 0.0;
    lfoShValue_ = 0.0;
    busHpf_.reset();
    dcBlockerL_.reset();
    dcBlockerR_.reset();
    bbdChorus_.reset();
}

void K3StandaloneEngine::setPatch(const K3Patch& patch) noexcept {
    patch_ = patch;
}

void K3StandaloneEngine::setAdditiveHarmonics(const AdditiveHarmonics& harmonics) noexcept {
    if (harmonics == additiveHarmonics_)
        return;
    additiveHarmonics_ = harmonics;
    rebuildAdditiveWaveMips();
}

void K3StandaloneEngine::setVintageDrift(float drift01) noexcept {
    vintageDrift_ = std::clamp(drift01, 0.0f, 1.0f);
    for (int i = 0; i < kMaxVoices; ++i) {
        const double sign = (i & 1) ? 1.0 : -1.0;
        const double mag = 0.4 + 0.1 * double(i % 5);
        auto& v = voices_[static_cast<size_t>(i)];
        v.vcf.setChipFingerprint(sign * 0.007 * (0.3 + 0.7 * double(vintageDrift_)),
                                 1.0 + sign * 0.006 * double(vintageDrift_));
        v.cutoffTrim = 1.0 + sign * 0.012 * mag * double(vintageDrift_);
        v.pitchTrim = 1.0 + sign * 0.00035 * mag * double(vintageDrift_);
    }
}

void K3StandaloneEngine::buildCleanRoomWaveTables() noexcept {
    // 100% clean-room mathematical harmonic spectra for waves 1..31 (0 = silence).
    // Zero ROM sample bytes embedded; every wave is synthesized purely from mathematical harmonic series!
    auto synthFromHarmonics = [&](int wIdx, const std::array<double, 64>& amp) noexcept {
        for (int m = 0; m < kNumMips; ++m) {
            const int maxH = std::min(64, kMipMaxHarm[m]);
            auto& tbl = romEqTables_[static_cast<size_t>(wIdx)][static_cast<size_t>(m)];
            float peak = 1e-6f;
            for (int i = 0; i < kTableSize; ++i) {
                const double ph = kTwoPi * double(i) / double(kTableSize);
                double sum = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double a = amp[static_cast<size_t>(h - 1)];
                    if (a != 0.0)
                        sum += a * std::sin(ph * double(h));
                }
                tbl[static_cast<size_t>(i)] = static_cast<float>(sum);
                peak = std::max(peak, std::abs(tbl[static_cast<size_t>(i)]));
            }
            const float norm = (peak > 1e-5f) ? (0.89f / peak) : 0.0f;
            for (int i = 0; i < kTableSize; ++i)
                tbl[static_cast<size_t>(i)] *= norm;
        }
    };

    // Wave 0: Off (silence)
    for (int m = 0; m < kNumMips; ++m)
        romEqTables_[0][static_cast<size_t>(m)].fill(0.0f);

    for (int w = 1; w <= 31; ++w) {
        std::array<double, 64> a{};
        switch (w) {
            case 1:  // Brass Harm 1: strong H1..H4 + H11 formant
                for (int h = 1; h <= 24; ++h) a[h - 1] = 1.0 / (0.8 + 0.35 * h) + 0.45 * std::exp(-0.5 * std::pow((h - 3.2) / 1.4, 2.0)) + 0.35 * std::exp(-0.5 * std::pow((h - 11.0) / 1.5, 2.0));
                break;
            case 2:  // Metallic Reed: 4k+1 harmonics (1, 3, 4, 9, 13, 17, 21, 25)
                a[0]=0.80; a[2]=0.68; a[3]=0.80; a[8]=0.62; a[12]=0.50; a[16]=0.48; a[20]=0.42; a[24]=0.30; a[28]=0.22;
                break;
            case 3:  // Thin Even Overtone comb
                for (int h = 2; h <= 36; h += 2) a[h - 1] = 1.0 / (1.0 + 0.08 * h);
                a[2] = 0.45;
                break;
            case 4:  // Warm Horn (smooth low rolloff + subtle high presence)
                a[0]=1.0; a[1]=0.73; a[2]=0.30; a[3]=0.10; a[8]=0.09; a[9]=0.11; a[13]=0.11; a[14]=0.11; a[22]=0.10;
                break;
            case 5:  // Nasal Formant (centered at H4-H5)
                a[0]=0.18; a[1]=0.55; a[2]=0.42; a[3]=0.92; a[4]=1.00; a[5]=0.25; a[6]=0.10;
                break;
            case 6:  // Mellow Brass
                a[0]=1.00; a[1]=0.30; a[2]=0.10; a[13]=0.10;
                break;
            case 7:  // Bright Clavinet comb (flat spectrum missing every 5th)
                for (int h = 1; h <= 32; ++h) if (h % 5 != 0) a[h - 1] = 0.85 / std::pow(double(h), 0.15);
                break;
            case 8:  // Rich String Saw
                for (int h = 1; h <= 32; ++h) a[h - 1] = std::exp(-0.11 * (h - 1));
                break;
            case 9:  // Hollow 4n+1 Formant (1, 5, 9, 13, 17, 21)
                a[0]=1.00; a[4]=0.65; a[8]=0.46; a[12]=0.30; a[16]=0.60; a[20]=0.16; a[24]=0.12;
                break;
            case 10: // Acoustic Piano spectral profile
                a[0]=1.00; a[1]=0.38; a[2]=0.40; a[3]=0.21; a[6]=0.10; a[7]=0.10; a[12]=0.15; a[18]=0.10;
                break;
            case 11: // Octave Reed (dominant 2nd + 6th/7th)
                a[0]=0.55; a[1]=1.00; a[2]=0.19; a[3]=0.24; a[5]=0.31; a[6]=0.33; a[10]=0.15;
                break;
            case 12: // Tine Electric Piano
                a[0]=1.00; a[1]=0.33; a[2]=0.13; a[4]=0.07; a[6]=0.04;
                break;
            case 13: // Soft Saw Brass
                a[0]=1.00; a[1]=0.76; a[2]=0.37; a[3]=0.12; a[12]=0.08;
                break;
            case 14: // Glass Organ (even drawbars 2, 4, 6, 8, 11)
                a[0]=0.16; a[1]=0.70; a[3]=0.50; a[5]=1.00; a[7]=0.50; a[10]=0.33; a[12]=0.14;
                break;
            case 15: // Upper Chime (H6 & H13 clusters)
                a[0]=0.30; a[2]=0.45; a[3]=0.52; a[4]=0.60; a[5]=1.00; a[11]=0.32; a[12]=0.78; a[13]=0.54; a[14]=0.38;
                break;
            case 16: // Seventh Bell (1, 2, 3, 7)
                a[0]=1.00; a[1]=0.24; a[2]=0.35; a[5]=0.09; a[6]=0.63;
                break;
            case 17: // Pinched Harmonic Pluck
                a[0]=0.26; a[1]=0.53; a[4]=0.40; a[5]=1.00; a[6]=0.27; a[8]=0.40; a[12]=0.34; a[13]=0.40; a[17]=0.28;
                break;
            case 18: // Ensemble Pulse-Saw
                for (int h = 1; h <= 28; ++h) a[h - 1] = ((h % 2 == 0) ? 1.05 : 0.85) / std::pow(double(h), 0.38);
                break;
            case 19: // Octave Sub-Two (H1 + strong H2)
                a[0]=0.75; a[1]=1.00; a[2]=0.19; a[3]=0.12; a[4]=0.12;
                break;
            case 20: // Vocal Formant
                for (int h = 1; h <= 24; ++h) a[h - 1] = 0.7 / std::pow(double(h), 0.55) + 0.35 * std::exp(-0.5 * std::pow((h - 8.5) / 1.8, 2.0));
                break;
            case 21: // Pure 2nd Harmonic + 14th chime
                a[1]=1.00; a[13]=0.07;
                break;
            case 22: // Wood Mallet (H2, H3, H4)
                a[1]=0.53; a[2]=0.67; a[3]=1.00;
                break;
            case 23: // High Bell 7th/14th/23rd
                a[1]=0.11; a[2]=0.11; a[6]=0.43; a[13]=1.00; a[22]=0.27;
                break;
            case 24: // Metallic Organ (2, 3, 5, 7, 9, 21)
                a[1]=0.51; a[2]=1.00; a[4]=0.30; a[6]=0.30; a[8]=0.20; a[10]=0.11; a[12]=0.11; a[14]=0.11; a[20]=0.51;
                break;
            case 25: // Plucked Wire (1, 2, 3 + upper H18-19)
                a[0]=1.00; a[1]=0.82; a[2]=0.82; a[3]=0.35; a[4]=0.24; a[9]=0.24; a[10]=0.24; a[17]=0.30; a[18]=0.41;
                break;
            case 26: // Mid Bandpass Formant (H4..H11)
                for (int h = 2; h <= 16; ++h) a[h - 1] = std::exp(-0.5 * std::pow((h - 7.5) / 3.2, 2.0));
                break;
            case 27: // Full Organ Drawbars
                a[0]=1.00; a[1]=0.64; a[2]=0.68; a[3]=0.48; a[4]=0.64; a[5]=0.64; a[6]=0.44; a[7]=0.32; a[8]=0.28;
                break;
            case 28: // Double Reed Oboe
                a[0]=0.50; a[1]=1.00; a[2]=0.57; a[3]=0.39; a[4]=0.18; a[5]=0.29; a[8]=0.25; a[9]=0.25; a[10]=0.29; a[12]=0.25;
                break;
            case 29: // Classic Square (odd harmonics 1/h)
                for (int h = 1; h <= 63; h += 2) a[h - 1] = 1.0 / double(h);
                break;
            case 30: // Classic Sawtooth (all harmonics 1/h)
                for (int h = 1; h <= 64; ++h) a[h - 1] = 1.0 / double(h);
                break;
            case 31: // Pure Sine (H1 only)
                a[0] = 1.0;
                break;
        }
        synthFromHarmonics(32 - w, a);
    }
}

void K3StandaloneEngine::rebuildAdditiveWaveMips() noexcept {
    double refPeak = 1e-6;
    for (int m = 0; m < kNumMips; ++m) {
        const int maxH = kMipMaxHarm[m];
        auto& tbl = additiveMips_[static_cast<size_t>(m)];
        double localPeak = 0.0;
        std::array<double, kTableSize> tmp{};
        for (int i = 0; i < kTableSize; ++i) {
            const double ph = kTwoPi * double(i) / double(kTableSize);
            double sum = 0.0;
            for (int h = 1; h <= maxH; ++h) {
                const uint8_t lv = additiveHarmonics_[static_cast<size_t>(h - 1)];
                if (lv != 0u)
                    sum += double(lv) * std::sin(ph * double(h));
            }
            tmp[static_cast<size_t>(i)] = sum;
            localPeak = std::max(localPeak, std::abs(sum));
        }
        if (m == 0)
            refPeak = std::max(localPeak, 1.0);
        const double normPeak = std::max(refPeak, localPeak);
        const double scale = (normPeak > 1e-9) ? (0.89 / normPeak) : 0.0;
        for (int i = 0; i < kTableSize; ++i)
            tbl[static_cast<size_t>(i)] = static_cast<float>(tmp[static_cast<size_t>(i)] * scale);
    }
}

double K3StandaloneEngine::sampleWave(int waveIdx, double phase01, double freqHz) const noexcept {
    if (waveIdx <= 0 || waveIdx >= 33)
        return 0.0;

    // Select octave bandlimit mipmap so highest harmonic stays cleanly below Nyquist (and 20.8 kHz K3 ceiling)
    const double nyquist = std::min(0.45 * sampleRate_, 20500.0);
    const double maxAllowedHarm = nyquist / std::max(10.0, freqHz);
    int mip = 5;
    for (int m = 0; m < kNumMips; ++m) {
        if (double(kMipMaxHarm[m]) <= maxAllowedHarm) {
            mip = m;
            break;
        }
    }

    const auto& tbl = (waveIdx == 32)
        ? additiveMips_[static_cast<size_t>(mip)]
        : romEqTables_[static_cast<size_t>(waveIdx)][static_cast<size_t>(mip)];

    const double pos = phase01 * double(kTableSize);
    const int idx0 = static_cast<int>(pos) & kTableMask;
    const int idx1 = (idx0 + 1) & kTableMask;
    double frac = pos - std::floor(pos);
    if (authenticDac_) {
        // Authentic 3-bit (8-substep) hardware linear interpolator + 8-bit R-2R DAC quantization
        frac = std::floor(frac * 8.0) * 0.125;
    }
    double val = double(tbl[static_cast<size_t>(idx0)]) + frac * (double(tbl[static_cast<size_t>(idx1)]) - double(tbl[static_cast<size_t>(idx0)]));
    if (authenticDac_)
        val = std::round(val * 127.0) * (1.0 / 127.0);
    return val;
}

double K3StandaloneEngine::noteToHz(double semi) const noexcept {
    if (customNoteHz_ != nullptr) {
        const double clamped = std::clamp(semi, 0.0, 127.0);
        const int n0 = static_cast<int>(std::floor(clamped));
        const int n1 = std::min(127, n0 + 1);
        const double frac = clamped - double(n0);
        const double f0 = std::max(1.0, (*customNoteHz_)[static_cast<size_t>(n0)]);
        const double f1 = std::max(1.0, (*customNoteHz_)[static_cast<size_t>(n1)]);
        return f0 * std::pow(f1 / f0, frac) * masterTuneRatio_;
    }
    return 440.0 * std::exp2((semi - 69.0) * (1.0 / 12.0)) * masterTuneRatio_;
}

uint32_t K3StandaloneEngine::nextNoise() noexcept {
    noiseState_ ^= noiseState_ << 13;
    noiseState_ ^= noiseState_ >> 17;
    noiseState_ ^= noiseState_ << 5;
    return noiseState_;
}

int K3StandaloneEngine::allocateVoice(int midiNote) noexcept {
    if (patch_.monoMode)
        return 0;

    const int limit = std::clamp(maxPoly_, 1, kMaxVoices);
    // 1. Re-use same note if already playing
    for (int i = 0; i < limit; ++i) {
        if (voices_[static_cast<size_t>(i)].active && voices_[static_cast<size_t>(i)].midiNote == midiNote)
            return i;
    }
    // 2. Idle voice
    for (int i = 0; i < limit; ++i) {
        if (!voices_[static_cast<size_t>(i)].active || voices_[static_cast<size_t>(i)].vcaEnv.stage == EnvStage::Idle)
            return i;
    }
    // 3. Oldest releasing voice
    int best = -1;
    uint64_t bestAge = UINT64_MAX;
    for (int i = 0; i < limit; ++i) {
        const auto& v = voices_[static_cast<size_t>(i)];
        if (!v.keyHeld && v.age < bestAge) {
            bestAge = v.age;
            best = i;
        }
    }
    if (best >= 0)
        return best;
    // 4. Oldest voice overall
    best = 0;
    bestAge = voices_[0].age;
    for (int i = 1; i < limit; ++i) {
        if (voices_[static_cast<size_t>(i)].age < bestAge) {
            bestAge = voices_[static_cast<size_t>(i)].age;
            best = i;
        }
    }
    return best;
}

void K3StandaloneEngine::noteOn(int midiNote, int velocity7) noexcept {
    const int note = std::clamp(midiNote, 0, 127);
    if (velocity7 <= 0) {
        noteOff(note);
        return;
    }
    const int vel = std::clamp(velocity7, 1, 127);

    bool anyHeldBefore = false;
    const int limit = patch_.monoMode ? 1 : std::clamp(maxPoly_, 1, kMaxVoices);
    for (int i = 0; i < limit; ++i) {
        if (voices_[static_cast<size_t>(i)].active && (voices_[static_cast<size_t>(i)].keyHeld || voices_[static_cast<size_t>(i)].sustained)) {
            anyHeldBefore = true;
            break;
        }
    }

    const int idx = allocateVoice(note);
    auto& v = voices_[static_cast<size_t>(idx)];
    const bool legatoMono = patch_.monoMode && anyHeldBefore && v.active;

    v.active = true;
    v.keyHeld = true;
    v.sustained = false;
    v.midiNote = note;
    v.velocity = vel;
    v.polyPressure = 0;
    v.age = ++noteCounter_;
    v.targetPitchSemi = double(note);

    if (!patch_.portaOn || patch_.portaSpeed == 0u || !hasLastNote_) {
        v.curPitchSemi = v.targetPitchSemi;
    } else if (!legatoMono) {
        v.curPitchSemi = lastMonoNoteSemi_;
    }
    lastMonoNoteSemi_ = v.targetPitchSemi;
    hasLastNote_ = true;

    v.vcaEnv.trigger(!legatoMono && v.vcaEnv.level < 0.02);
    v.vcfEnv.trigger(!legatoMono && v.vcfEnv.level < 0.02);
    v.autoBendEnv = 1.0;

    if (!anyHeldBefore)
        lfoDelayEnv_ = (patch_.delayTime == 0u) ? 1.0 : 0.0;
}

void K3StandaloneEngine::noteOff(int midiNote) noexcept {
    const int note = std::clamp(midiNote, 0, 127);
    const int limit = std::clamp(maxPoly_, 1, kMaxVoices);
    for (int i = 0; i < limit; ++i) {
        auto& v = voices_[static_cast<size_t>(i)];
        if (!v.active || v.midiNote != note || !v.keyHeld)
            continue;
        v.keyHeld = false;
        if (sustainDown_) {
            v.sustained = true;
        } else {
            v.vcaEnv.release();
            v.vcfEnv.release();
        }
    }
}

void K3StandaloneEngine::setPitchBend14(int value14) noexcept {
    const int clamped = std::clamp(value14, 0, 16383);
    pitchBendNorm_ = (clamped == 8192) ? 0.0 : (double(clamped - 8192) / 8192.0);
}

void K3StandaloneEngine::setModWheel7(int value7) noexcept {
    modWheel01_ = double(std::clamp(value7, 0, 127)) * (1.0 / 127.0);
}

void K3StandaloneEngine::setChannelPressure7(int value7) noexcept {
    chanPressure01_ = double(std::clamp(value7, 0, 127)) * (1.0 / 127.0);
}

void K3StandaloneEngine::setPolyPressure7(int midiNote, int value7) noexcept {
    const int note = std::clamp(midiNote, 0, 127);
    const int p = std::clamp(value7, 0, 127);
    for (auto& v : voices_) {
        if (v.active && v.midiNote == note)
            v.polyPressure = p;
    }
}

void K3StandaloneEngine::setSustainPedal(bool down) noexcept {
    if (sustainDown_ == down)
        return;
    sustainDown_ = down;
    if (!sustainDown_) {
        for (auto& v : voices_) {
            if (v.active && v.sustained && !v.keyHeld) {
                v.sustained = false;
                v.vcaEnv.release();
                v.vcfEnv.release();
            }
        }
    }
}

void K3StandaloneEngine::setVolumeCc7(int value7) noexcept {
    cc7Volume01_ = double(std::clamp(value7, 0, 127)) * (1.0 / 127.0);
}

void K3StandaloneEngine::allNotesOff() noexcept {
    sustainDown_ = false;
    for (auto& v : voices_) {
        if (v.active) {
            v.keyHeld = false;
            v.sustained = false;
            v.vcaEnv.release();
            v.vcfEnv.release();
        }
    }
}

void K3StandaloneEngine::allSoundOff() noexcept {
    sustainDown_ = false;
    for (auto& v : voices_) {
        v.active = false;
        v.keyHeld = false;
        v.sustained = false;
        v.vcaEnv.reset();
        v.vcfEnv.reset();
        v.vcf.reset();
    }
    busHpf_.reset();
    dcBlockerL_.reset();
    dcBlockerR_.reset();
    bbdChorus_.clearAudioState();
}

void K3StandaloneEngine::render(float* outL, float* outR, int numSamples) noexcept {
    if (outL == nullptr || numSamples <= 0)
        return;
    if (outR == nullptr)
        outR = outL;

    const double vcaAtkInc   = attackIncrementFor(patch_.vcaAttack, sampleRate_);
    const double vcaDecCoeff = decayReleaseCoeffFor(patch_.vcaDecay, sampleRate_);
    const double vcaSusLevel = double(std::min<uint8_t>(patch_.vcaSustain, 31u)) * (1.0 / 31.0);
    const double vcaRelCoeff = decayReleaseCoeffFor(patch_.vcaRelease, sampleRate_);

    const double vcfAtkInc   = attackIncrementFor(patch_.vcfAttack, sampleRate_);
    const double vcfDecCoeff = decayReleaseCoeffFor(patch_.vcfDecay, sampleRate_);
    const double vcfSusLevel = double(std::min<uint8_t>(patch_.vcfSustain, 31u)) * (1.0 / 31.0);
    const double vcfRelCoeff = decayReleaseCoeffFor(patch_.vcfRelease, sampleRate_);

    const double lfoInc      = lfoHzFor(patch_.lfoSpeed) * invSampleRate_;
    const double dlyInc      = delayRateFor(patch_.delayTime, sampleRate_);
    const double portaRate   = (patch_.portaOn && patch_.portaSpeed > 0u)
        ? (1.0 / std::max(1.0, 0.004 * std::pow(240.0, double(patch_.portaSpeed) / 99.0) * sampleRate_))
        : 1.0;

    // 16' = -12 semi, 8' = 0 semi, 4' = +12 semi (matching 6P-16 verified A4=440 Hz @ 8', A4=220 Hz @ 16')
    const double osc1RangeSemi = (int(std::min<uint8_t>(patch_.osc1Range, 2u)) - 1) * 12.0;
    const double osc2DetuneSemi = double(patch_.osc2Coarse) + double(patch_.osc2Fine) * (1.0 / 32.0);
    const double effBendRange = (pitchBendOverride_ > 0) ? double(pitchBendOverride_) : double(patch_.pitchBendRange);
    const double bendSemi = pitchBendNorm_ * effBendRange;
    const double autoBendMaxSemi = double(patch_.autoBendDepth) * (24.0 / 31.0);

    const double baseCutoffOct = double(patch_.vcfCutoff) * (10.2 / 99.0);
    const double resoK = (double(std::min<uint8_t>(patch_.vcfResonance, 31u)) / 31.0) * 4.32;
    const double hpfHz = (patch_.lowCutHpf == 0u)
        ? 5.0
        : (14.0 * std::exp2((double(patch_.lowCutHpf) / 31.0) * 6.75));
    const double masterPatchGain = (double(std::min<uint8_t>(patch_.vcaLevel, 31u)) / 31.0) * cc7Volume01_;

    const int limit = patch_.monoMode ? 1 : std::clamp(maxPoly_, 1, kMaxVoices);

    for (int i = 0; i < numSamples; ++i) {
        // 1. Global LFO & Delay envelope (matches 6P-16 7 LFO shapes)
        lfoDelayEnv_ = std::min(1.0, lfoDelayEnv_ + dlyInc);
        const double prevLfoPh = lfoPhase_;
        lfoPhase_ += lfoInc;
        if (lfoPhase_ >= 1.0) {
            lfoPhase_ -= 1.0;
            lfoShValue_ = double(int32_t(nextNoise())) * (1.0 / 2147483648.0);
        } else if (prevLfoPh < 0.5 && lfoPhase_ >= 0.5 && patch_.lfoShape >= 5u) {
            lfoShValue_ = double(int32_t(nextNoise())) * (1.0 / 2147483648.0);
        }

        double lfoRaw = 0.0;
        switch (patch_.lfoShape) {
            case 0: // Triangle
                lfoRaw = (lfoPhase_ < 0.5) ? (4.0 * lfoPhase_ - 1.0) : (3.0 - 4.0 * lfoPhase_);
                break;
            case 1: // Saw Up
                lfoRaw = 2.0 * lfoPhase_ - 1.0;
                break;
            case 2: // Saw Down
                lfoRaw = 1.0 - 2.0 * lfoPhase_;
                break;
            case 3: // Unipolar Square +
                lfoRaw = (lfoPhase_ >= 0.5) ? 1.0 : 0.0;
                break;
            case 4: // Bipolar Square +/-
                lfoRaw = (lfoPhase_ >= 0.5) ? 1.0 : -1.0;
                break;
            case 5: // Sample & Hold
                lfoRaw = lfoShValue_;
                break;
            case 6: // Stepped Random Vibrato (3-bit quantized S&H matching L4051 ANL A,#0E0H)
                lfoRaw = std::round(lfoShValue_ * 4.0) * 0.25;
                break;
        }
        const double lfoDelayed = lfoRaw * lfoDelayEnv_;

        const double whiteNoise = (double(int32_t(nextNoise())) * (1.0 / 2147483648.0)) * 0.55;
        double sumL = 0.0;
        double sumR = 0.0;

        for (int vIdx = 0; vIdx < limit; ++vIdx) {
            auto& v = voices_[static_cast<size_t>(vIdx)];
            if (!v.active) {
                v.vcf.decayIdle();
                continue;
            }

            const double vcaEg = v.vcaEnv.step(vcaAtkInc, vcaDecCoeff, vcaSusLevel, vcaRelCoeff);
            const double vcfEg = v.vcfEnv.step(vcfAtkInc, vcfDecCoeff, vcfSusLevel, vcfRelCoeff);
            if (v.vcaEnv.stage == EnvStage::Idle) {
                v.active = false;
                v.vcf.decayIdle();
                continue;
            }

            // Portamento glide & Auto-Bend pitch decay
            if (portaRate >= 1.0) {
                v.curPitchSemi = v.targetPitchSemi;
            } else {
                const double diff = v.targetPitchSemi - v.curPitchSemi;
                const double stepSemi = 84.0 * portaRate;
                if (std::abs(diff) <= stepSemi) v.curPitchSemi = v.targetPitchSemi;
                else v.curPitchSemi += (diff > 0.0 ? stepSemi : -stepSemi);
            }
            if (v.autoBendEnv > 0.0)
                v.autoBendEnv = std::max(0.0, v.autoBendEnv - dlyInc);

            const double pressure01 = std::max(chanPressure01_, double(v.polyPressure) * (1.0 / 127.0));
            const double velBipolar = (double(v.velocity) - 64.0) * (1.0 / 63.0);

            // Pitch modulation: Bend + AutoBend + LFO/ModWheel/Pressure Vibrato
            const double vibDepthSemi = (double(patch_.lfoToOsc) * (1.0 / 31.0) * 1.8
                                       + modWheel01_ * 1.2
                                       + pressure01 * (double(patch_.pressToLfoOsc) / 15.0) * 1.2);
            const double pitchModSemi = bendSemi
                                      + autoBendMaxSemi * v.autoBendEnv
                                      + lfoDelayed * vibDepthSemi;

            const double osc1Semi = v.curPitchSemi + osc1RangeSemi + pitchModSemi;
            const double osc2Semi = osc1Semi + osc2DetuneSemi;
            const double freq1 = noteToHz(osc1Semi) * v.pitchTrim;
            const double freq2 = noteToHz(osc2Semi) * v.pitchTrim;

            const double s1 = sampleWave(patch_.osc1Wave, v.phase1, freq1);
            const double s2 = sampleWave(patch_.osc2Wave, v.phase2, freq2);

            v.phase1 += freq1 * invSampleRate_;
            v.phase1 -= std::floor(v.phase1);
            v.phase2 += freq2 * invSampleRate_;
            v.phase2 -= std::floor(v.phase2);

            // Osc 1 / Osc 2 Balance + Pressure->Balance + Wave 33 Analog Noise VCA (verified at L2122 & L257A)
            const double balNorm = std::clamp((double(patch_.balance) + 15.0) * (1.0 / 30.0)
                                              + pressure01 * (double(patch_.pressToBalance) / 15.0) * 0.5,
                                              0.0, 1.0);
            const double g1 = (patch_.osc1Wave >= 1u && patch_.osc1Wave <= 32u) ? (1.0 - balNorm) : 0.0;
            const double g2 = (patch_.osc2Wave >= 1u && patch_.osc2Wave <= 32u) ? balNorm : 0.0;
            double gNoise = 0.0;
            if (patch_.osc1Wave == 33u && patch_.osc2Wave == 33u) gNoise = 1.0;
            else if (patch_.osc1Wave == 33u) gNoise = 1.0 - balNorm;
            else if (patch_.osc2Wave == 33u) gNoise = balNorm;

            const double oscMix = (s1 * g1 + s2 * g2 + whiteNoise * gNoise) * 0.85;

            // SSM2044 VCF Cutoff (Octaves above 18 Hz): Base + Key->VCF + Vel->VCF + VCF EG + LFO->VCF + Press->VCF
            const double keyRelOct = (v.curPitchSemi - 60.0) * (1.0 / 12.0);
            const double keyVcfOct = keyRelOct * (double(patch_.keyToVcf) / 15.0);
            const double velVcfOct = velBipolar * (double(patch_.velToVcf) / 15.0) * 2.2;
            const double egVcfOct  = vcfEg * (double(patch_.vcfEnvAmount) / 31.0) * 5.8;
            const double lfoVcfOct = lfoDelayed * (double(patch_.lfoToVcf) / 31.0) * 2.5;
            const double prsVcfOct = pressure01 * (double(patch_.pressToVcf) / 15.0) * 2.4;
            const double totalOct  = baseCutoffOct + keyVcfOct + velVcfOct + egVcfOct + lfoVcfOct + prsVcfOct;
            const double cutoffHz  = std::clamp(18.0 * std::exp2(totalOct) * v.cutoffTrim, 18.0, 20500.0);

            const double vcfOut = v.vcf.process(oscMix, cutoffHz, resoK);

            // Per-voice VCA: VCA EG * Velocity->VCA (bipolar -15..+15) * Key->VCA (0..15)
            const double velNorm = double(v.velocity) * (1.0 / 127.0);
            const double velAmt = double(patch_.velToVca) / 15.0;
            const double velGain = (velAmt >= 0.0)
                ? ((1.0 - velAmt) + velAmt * velNorm)
                : ((1.0 + velAmt) + (-velAmt) * (1.0 - velNorm));
            const double keyVcaGain = std::clamp(1.0 - std::max(0.0, keyRelOct) * (double(patch_.keyToVca) / 15.0) * 0.18, 0.25, 1.40);
            const double voiceSample = vcfOut * vcaEg * velGain * keyVcaGain;

            const double pan = (voiceSpread_ > 0.001f && limit > 1)
                ? (((vIdx & 1) ? 1.0 : -1.0) * double(voiceSpread_) * (0.45 + 0.55 * double(vIdx) / double(limit - 1)))
                : 0.0;
            const double ang = (pan + 1.0) * 0.7853981633974483;
            sumL += voiceSample * std::cos(ang) * 1.41421356;
            sumR += voiceSample * std::sin(ang) * 1.41421356;
        }

        // Global 1-pole OTA Low-Cut HPF + BA6110 Master VCA (with LFO Tremolo & Pressure->VCA)
        const double tremolo = 1.0 + lfoDelayed * (double(patch_.lfoToVca) / 31.0) * 0.65;
        const double prsVca  = 1.0 + chanPressure01_ * (double(patch_.pressToVca) / 15.0) * 0.45;
        const double mstGain = std::clamp(masterPatchGain * tremolo * prsVca, 0.0, 1.8);

        const double monoBus = 0.5 * (sumL + sumR) * 0.36;
        const double hpfMono = busHpf_.process(monoBus, hpfHz, sampleRate_);
        const double vcaMono = Ba6110Ota::processVca(hpfMono, mstGain * 1.35);

        double chL = 0.0, chR = 0.0;
        if (patch_.chorus == 0u && voiceSpread_ > 0.001f) {
            chL = Ba6110Ota::processVca(sumL * 0.36, mstGain * 1.35);
            chR = Ba6110Ota::processVca(sumR * 0.36, mstGain * 1.35);
        } else {
            bbdChorus_.processMode(vcaMono, patch_.chorus, chL, chR);
        }
        outL[i] = static_cast<float>(dcBlockerL_.processFixed(chL));
        outR[i] = static_cast<float>(dcBlockerR_.processFixed(chR));
    }
}

void K3StandaloneEngine::getWavePreview128(int waveIdx, std::array<float, 128>& out) const noexcept {
    if (waveIdx <= 0) {
        out.fill(0.0f);
        return;
    }
    if (waveIdx == 33) {
        uint32_t s = 0x13579BDFu;
        for (int i = 0; i < 128; ++i) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            out[static_cast<size_t>(i)] = static_cast<float>(double(int32_t(s)) * (0.7 / 2147483648.0));
        }
        return;
    }
    const auto& tbl = (waveIdx == 32)
        ? additiveMips_[0]
        : romEqTables_[static_cast<size_t>(std::clamp(waveIdx, 1, 31))][0];
    for (int i = 0; i < 128; ++i)
        out[static_cast<size_t>(i)] = tbl[static_cast<size_t>((i * 4) & kTableMask)];
}

std::array<float, 6> K3StandaloneEngine::hardwareVoiceLevels() const noexcept {
    std::array<float, 6> out{};
    for (int i = 0; i < kMaxVoices; ++i) {
        if (voices_[static_cast<size_t>(i)].active)
            out[static_cast<size_t>(i % 6)] = std::max(out[static_cast<size_t>(i % 6)],
                                                       static_cast<float>(voices_[static_cast<size_t>(i)].vcaEnv.level));
    }
    return out;
}

int K3StandaloneEngine::activeVoiceCount() const noexcept {
    int n = 0;
    for (const auto& v : voices_) {
        if (v.active && v.vcaEnv.stage != EnvStage::Idle)
            ++n;
    }
    return n;
}

} // namespace k3
