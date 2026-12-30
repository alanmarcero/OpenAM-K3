// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginProcessor.h"
#include "plugin/PluginEditor.h"
#include "K3BinaryData.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

namespace k3_plugin {

namespace {

constexpr const char* kPluginFolderName = "OpenAM-K3";
constexpr const char* kBankAlanMA = "k3_alan_m_a";
constexpr const char* kBankAlanMB = "k3_alan_m_b";
constexpr const char* kBankHwFactory = "k3_hw_factory";

void copyTruncated(char* dst, size_t cap, const juce::String& src) noexcept {
    if (dst == nullptr || cap == 0u)
        return;
    const auto utf8 = src.toStdString();
    const size_t n = std::min(cap - 1u, utf8.size());
    if (n > 0u)
        std::memcpy(dst, utf8.data(), n);
    dst[n] = '\0';
}

juce::String stripLeadingSlotNumber(const juce::String& name) {
    auto s = name.trim();
    int i = 0;
    while (i < s.length() && i < 3 && juce::CharacterFunctions::isDigit(s[i]))
        ++i;
    if (i > 0 && i < s.length() && (s[i] == ' ' || s[i] == '-' || s[i] == ':')) {
        while (i < s.length() && (s[i] == ' ' || s[i] == '-' || s[i] == ':'))
            ++i;
        return s.substring(i).trim();
    }
    return s;
}

juce::String formatNumberedPatchName(int slot0to49, const juce::String& baseName) {
    const auto clean = stripLeadingSlotNumber(baseName);
    const auto num = juce::String(std::clamp(slot0to49 + 1, 1, 50)).paddedLeft('0', 2);
    return clean.isEmpty() ? (num + " Hybrid Tone") : (num + " " + clean);
}

juce::File sidecarNamesFileFor(const juce::File& syxFile) {
    return syxFile.withFileExtension(".names");
}

void writeSidecarNamesFile(const juce::File& syxFile,
                           const std::array<juce::String, k3::kTonesPerBank>& names) {
    if (syxFile == juce::File())
        return;
    juce::StringArray lines;
    for (int i = 0; i < k3::kTonesPerBank; ++i)
        lines.add(stripLeadingSlotNumber(names[static_cast<size_t>(i)]));
    sidecarNamesFileFor(syxFile).replaceWithText(lines.joinIntoString("\n") + "\n");
}

void readSidecarNamesIfPresent(const juce::File& syxFile,
                               std::array<juce::String, k3::kTonesPerBank>& ioNames) {
    const auto nf = sidecarNamesFileFor(syxFile);
    if (!nf.existsAsFile())
        return;
    juce::StringArray lines;
    nf.readLines(lines);
    for (int i = 0; i < k3::kTonesPerBank && i < lines.size(); ++i) {
        const auto clean = lines[i].trim();
        if (clean.isNotEmpty())
            ioNames[static_cast<size_t>(i)] = formatNumberedPatchName(i, clean);
    }
}

bool isDefaultUserSlotName(const juce::String& name) {
    const auto stripped = stripLeadingSlotNumber(name).trim().toLowerCase();
    return stripped.isEmpty()
        || stripped == "user hybrid"
        || stripped == "user tone"
        || stripped == "hybrid tone"
        || suite::isInitPatchName(stripped);
}

} // namespace

ProcessorOptions& OpenAMK3Processor::globalDefaultOptions() noexcept {
    static ProcessorOptions sOpts;
    return sOpts;
}

OpenAMK3Processor::OpenAMK3Processor()
    : OpenAMK3Processor(globalDefaultOptions()) {}

OpenAMK3Processor::OpenAMK3Processor(const ProcessorOptions& opts)
    : juce::AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      opts_(opts),
      apvts_(*this, nullptr, "OpenAMK3Params", k3_params::createParameterLayout()),
      midiCc_(apvts_),
      patchManager_(kPluginFolderName)
{
    for (auto& b : boards_)
        b = std::make_unique<k3::K3Board>();
    initAfterConstruction();
}

OpenAMK3Processor::~OpenAMK3Processor() {
    if (lastSession_)
        lastSession_->shutdown();
    for (const auto& s : specs_)
        apvts_.removeParameterListener(s.id, this);
    apvts_.removeParameterListener(k3_params::kAuthenticDacId, this);
}

void OpenAMK3Processor::initAfterConstruction() {
    specs_ = k3_params::allSpecs();
    rawParams_.reserve(specs_.size());
    for (const auto& s : specs_) {
        rawParams_.push_back(apvts_.getRawParameterValue(s.id));
        apvts_.addParameterListener(s.id, this);
    }
    masterVolRaw_ = apvts_.getRawParameterValue(k3_params::kMasterVolId);
    authenticDacRaw_ = apvts_.getRawParameterValue(k3_params::kAuthenticDacId);
    apvts_.addParameterListener(k3_params::kAuthenticDacId, this);
    unisonRefs_.bind(apvts_);

    patchManager_.setDatabaseFile(dataDirectory().getChildFile("patch-db.json"));
    patchManager_.setCartridgeSlots({{"cart_a", "K3 Memory Cartridge (50 Tones)", {}}});

    settings_.loadDefaults(kPluginFolderName, settingsFile());
    rtDeferredMidi_.ensureSize(8192);
    clearActiveNoteMapRt();
    clearHwRoutingRt(true);
    rebuildCustomTuningTable();

    standalone_.prepare(sampleRate_);
    analogUnison_.prepare(sampleRate_);
    postFx_.prepare(sampleRate_);
    limiter_.prepare(sampleRate_);
    for (auto& b : boards_)
        b->setSampleRate(sampleRate_);

    loadBundledBanks();
    scanDiskUserBanks();
    rebuildPatchManager();

    // Cold-boot into Alan M Bank A slot 01 (or user-configured startup default patch)
    selectBankPatch(kBankAlanMA, 0);

    if (!opts_.disableRomAutoDiscovery)
        runRomAutoDiscovery();

    const auto defUri = patchManager_.defaultPatchUri();
    if (defUri.isNotEmpty()) {
        if (const auto* defRec = patchManager_.findByUri(defUri))
            selectBankPatch(defRec->bankId, defRec->slotIndex);
    }

    pushRtSettings();
    updateReportedLatency();

    const auto initState = capturePatchBlock();
    abSlots_.captureCurrentIntoActive(initState);
    undo_.reset(initState);

    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));

    if (!opts_.disableLastSession) {
        lastSession_ = std::make_unique<suite::LastSessionState>(*this, kPluginFolderName);
        lastSession_->initialize();
    }
}

juce::File OpenAMK3Processor::dataDirectory() const {
    if (opts_.isolatedDataDir != juce::File())
        return opts_.isolatedDataDir;
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile(kPluginFolderName);
}

juce::File OpenAMK3Processor::settingsFile() const {
    return dataDirectory().getChildFile("extended-preferences.xml");
}

juce::File OpenAMK3Processor::userBanksRoot() const {
    if (settings_.userLibraryDir.isNotEmpty()) {
        const juce::File custom(settings_.userLibraryDir);
        if (custom != juce::File())
            return custom;
    }
    return dataDirectory().getChildFile("UserBanks");
}

void OpenAMK3Processor::loadBundledBanks() {
    auto parseBundled = [](const char* id,
                           const char* title,
                           const void* data,
                           int size,
                           const char* (*nameFn)(int)) -> StoredBank {
        StoredBank sb;
        sb.id = id;
        sb.name = title;
        sb.kind = suite::BankKind::Factory;
        sb.readOnly = true;

        k3::ParsedSysex parsed;
        if (data != nullptr && size > 0
            && k3::parseK3Sysex(static_cast<const uint8_t*>(data), static_cast<size_t>(size), parsed)
            && parsed.hasBank) {
            sb.tones = parsed.bankTones;
            if (parsed.hasAdditiveWave) {
                sb.harmonics = parsed.additiveHarmonics;
                sb.hasHarmonics = true;
            }
        } else {
            const auto initRaw = k3::packTone(k3::makeInitPatch());
            sb.tones.fill(initRaw);
        }

        for (int i = 0; i < k3::kTonesPerBank; ++i)
            sb.names[static_cast<size_t>(i)] = formatNumberedPatchName(i, nameFn(i));
        return sb;
    };

    std::lock_guard<std::mutex> lock(bankMutex_);
    banks_.clear();
    banks_.push_back(parseBundled(kBankAlanMA,
                                  "Alan M Bank A",
                                  K3BinaryData::Alan_M_K3_Bank_A_syx,
                                  K3BinaryData::Alan_M_K3_Bank_A_syxSize,
                                  &k3::alanMBankAPatchName));
    banks_.push_back(parseBundled(kBankAlanMB,
                                  "Alan M Bank B",
                                  K3BinaryData::Alan_M_K3_Bank_B_syx,
                                  K3BinaryData::Alan_M_K3_Bank_B_syxSize,
                                  &k3::alanMBankBPatchName));
}

void OpenAMK3Processor::scanDiskUserBanks() {
    struct CandidateFile {
        juce::File file;
        bool readOnly = false;
    };
    std::vector<CandidateFile> syxFiles;
    const auto userDir = userBanksRoot();
    if (userDir.isDirectory()) {
        auto found = suite::PatchBankManager::collectPatchFiles(userDir, "syx", patchManager_.zipCacheDirectory(), true);
        for (const auto& f : found)
            syxFiles.push_back({f, false});
    }
    for (const auto& ext : patchManager_.externalSources()) {
        if (!ext.enabled)
            continue;
        const juce::File target(ext.path);
        auto found = suite::PatchBankManager::collectPatchFiles(target, "syx", patchManager_.zipCacheDirectory(), true);
        for (const auto& f : found)
            syxFiles.push_back({f, true});
    }

    std::lock_guard<std::mutex> lock(bankMutex_);
    // Retain factory, cartridge, and non-disk-scanned banks; replace scanned disk user banks
    banks_.erase(std::remove_if(banks_.begin(), banks_.end(), [](const StoredBank& b) {
        return b.fromDiskScan;
    }), banks_.end());

    for (const auto& cand : syxFiles) {
        const auto& f = cand.file;
        juce::MemoryBlock mb;
        if (!f.loadFileAsData(mb) || mb.getSize() == 0u)
            continue;
        k3::ParsedSysex parsed;
        if (!k3::parseK3Sysex(static_cast<const uint8_t*>(mb.getData()), mb.getSize(), parsed))
            continue;
        if (!parsed.hasBank && !parsed.hasSingleTone)
            continue;

        const juce::String bid = (cand.readOnly ? "k3_ext_" : "k3_user_")
            + juce::String::toHexString(static_cast<juce::int64>(
                suite::fnv1a64(f.getFullPathName().toRawUTF8(),
                               static_cast<size_t>(f.getFullPathName().getNumBytesAsUTF8()))));
        if (findBank(bid) != nullptr)
            continue;

        StoredBank sb;
        sb.id = bid;
        sb.name = f.getFileNameWithoutExtension();
        sb.kind = suite::BankKind::User;
        sb.readOnly = cand.readOnly;
        sb.fromDiskScan = true;
        sb.sourceFile = f;

        if (parsed.hasBank) {
            sb.tones = parsed.bankTones;
            for (int i = 0; i < k3::kTonesPerBank; ++i) {
                const auto p = k3::unpackTone(sb.tones[static_cast<size_t>(i)]);
                sb.names[static_cast<size_t>(i)] = k3::inferDescriptivePatchName(p, i);
            }
            readSidecarNamesIfPresent(f, sb.names);
        } else {
            const auto initRaw = k3::packTone(k3::makeInitPatch());
            sb.tones.fill(initRaw);
            sb.tones[0] = parsed.singleTone;
            for (int i = 0; i < k3::kTonesPerBank; ++i) {
                const auto p = k3::unpackTone(sb.tones[static_cast<size_t>(i)]);
                sb.names[static_cast<size_t>(i)] = (i == 0)
                    ? formatNumberedPatchName(0, f.getFileNameWithoutExtension())
                    : juce::String(k3::inferDescriptivePatchName(p, i));
            }
            readSidecarNamesIfPresent(f, sb.names);
        }
        if (parsed.hasAdditiveWave) {
            sb.harmonics = parsed.additiveHarmonics;
            sb.hasHarmonics = true;
        }
        banks_.push_back(std::move(sb));
    }
}

void OpenAMK3Processor::rebuildPatchManager() {
    std::vector<suite::BankRecord> records;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        records.reserve(banks_.size());
        for (size_t bi = 0u; bi < banks_.size(); ++bi) {
            const auto& sb = banks_[bi];
            suite::BankRecord br;
            br.id = sb.id;
            br.name = sb.name;
            br.kind = sb.kind;
            br.readOnly = sb.readOnly;
            br.originalIndex = static_cast<int>(bi);
            br.folderPath = sb.sourceFile;
            br.patches.reserve(k3::kTonesPerBank);
            for (int si = 0; si < k3::kTonesPerBank; ++si) {
                suite::PatchRecord pr;
                pr.uri = sb.id + "::" + juce::String(si);
                pr.bankId = sb.id;
                pr.bankIndex = static_cast<int>(bi);
                pr.slotIndex = si;
                pr.name = sb.names[static_cast<size_t>(si)];
                pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
                pr.contentHash = suite::fnv1a64(sb.tones[static_cast<size_t>(si)].data(), k3::kRawToneSize);
                pr.readOnly = sb.readOnly;
                pr.sourceFile = sb.sourceFile;
                br.patches.push_back(std::move(pr));
            }
            records.push_back(std::move(br));
        }
    }
    patchManager_.setBanks(std::move(records));
}

void OpenAMK3Processor::rescanUserBanks() {
    scanDiskUserBanks();
    rebuildPatchManager();
}

const OpenAMK3Processor::StoredBank* OpenAMK3Processor::findBank(const juce::String& id) const noexcept {
    for (const auto& b : banks_) {
        if (b.id == id)
            return &b;
    }
    return nullptr;
}

OpenAMK3Processor::StoredBank* OpenAMK3Processor::findBankMut(const juce::String& id) noexcept {
    for (auto& b : banks_) {
        if (b.id == id)
            return &b;
    }
    return nullptr;
}

void OpenAMK3Processor::runRomAutoDiscovery() {
    k3::K3RomSet discovered;
    juce::String hitPath;

    if (const char* envPath = std::getenv("OPENAM_K3_ROM_PATH")) {
        if (envPath[0] != '\0' && k3::ingestRomPath(discovered, envPath) && discovered.isComplete())
            hitPath = juce::String::fromUTF8(envPath);
    }

    if (!discovered.isComplete()) {
        for (const auto& dir : k3::defaultRomSearchPaths()) {
            if (k3::ingestRomPath(discovered, dir) && discovered.isComplete()) {
                hitPath = juce::String::fromUTF8(dir.c_str());
                break;
            }
        }
    }

    if (discovered.isComplete()) {
        juce::String msg;
        commitRomSet(discovered, hitPath, msg);
    }
}

bool OpenAMK3Processor::loadRomFileOrDir(const juce::File& file, juce::String& outMessage) {
    if (!file.exists()) {
        outMessage = "ROM path does not exist.";
        return false;
    }

    k3::K3RomSet candidate;
    k3::ingestRomPath(candidate, file.getFullPathName().toStdString());
    if (!candidate.isComplete()) {
        outMessage = "Incomplete K3 ROM set (need 6P-16 32KB OS + 6P-09 & 6P-10 32KB Wave ROMs).";
        return false;
    }
    return commitRomSet(candidate, file.getFullPathName(), outMessage);
}

bool OpenAMK3Processor::commitRomSet(const k3::K3RomSet& set, const juce::String& sourcePath, juce::String& outMsg) {
    if (!set.isComplete()) {
        outMsg = "Incomplete K3 ROM set.";
        return false;
    }

    // Extract 50 authentic factory tones from 6P-16 ROM image (0x42CB + 0xF0 ..)
    StoredBank hwBank;
    hwBank.id = kBankHwFactory;
    hwBank.name = "HW Factory ROM";
    hwBank.kind = suite::BankKind::HardwareRom;
    hwBank.readOnly = true;

    constexpr size_t kRomSramBase = 0x42CBu;
    for (int i = 0; i < k3::kTonesPerBank; ++i) {
        const size_t off = kRomSramBase + 0x00F0u + static_cast<size_t>(i) * k3::kRawToneSize;
        if (off + k3::kRawToneSize <= set.os6P16.size()) {
            std::memcpy(hwBank.tones[static_cast<size_t>(i)].data(), &set.os6P16[off], k3::kRawToneSize);
            hwBank.tones[static_cast<size_t>(i)][34] = k3::computeToneChecksum(hwBank.tones[static_cast<size_t>(i)]);
        }
        hwBank.names[static_cast<size_t>(i)] = formatNumberedPatchName(i, k3::romFactoryPatchName(i));
    }
    k3::RawStoredWave romStoredWave{};
    if (kRomSramBase + 0x0070u + k3::kRawStoredWaveSize <= set.os6P16.size()) {
        std::memcpy(romStoredWave.data(), &set.os6P16[kRomSramBase + 0x0070u], k3::kRawStoredWaveSize);
        hwBank.harmonics = k3::unpackStoredAdditiveWave(romStoredWave);
        hwBank.hasHarmonics = true;
    }

    std::array<k3::RawTone, k3::kTonesPerBank> activeBankTones{};
    std::array<k3::RawTone, k3::kTonesPerBank> cartBankTones{};
    k3::AdditiveHarmonics activeHarmonics{};
    k3::AdditiveHarmonics cartHarmonics{};
    bool hasCartHarmonics = false;
    {
        std::lock_guard<std::mutex> bLock(bankMutex_);
        auto* existing = findBankMut(kBankHwFactory);
        if (existing != nullptr)
            *existing = hwBank;
        else
            banks_.push_back(hwBank);

        const auto* curBank = findBank(currentBankId_);
        if (curBank == nullptr && !banks_.empty())
            curBank = &banks_.front();
        if (curBank != nullptr)
            activeBankTones = curBank->tones;
        if (const auto* cBank = findBank(lastCartridgeBankId_)) {
            cartBankTones = cBank->tones;
            cartHarmonics = cBank->harmonics;
            hasCartHarmonics = cBank->hasHarmonics;
        } else {
            cartBankTones = activeBankTones;
        }
        activeHarmonics = currentHarmonics_;
    }
    rebuildPatchManager();

    const auto curPatch = buildPatchFromApvts();
    const int curSlot = std::clamp(currentPatchIdx_.load(std::memory_order_acquire), 0, k3::kTonesPerBank - 1);

    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        const bool authDac = (authenticDacRaw_ == nullptr || authenticDacRaw_->load(std::memory_order_relaxed) >= 0.5f);
        for (int bi = 0; bi < kNumHwBoards; ++bi) {
            auto& b = boards_[static_cast<size_t>(bi)];
            b->setSampleRate(sampleRate_);
            if (!b->loadRomSet(set)) {
                outMsg = "Failed to initialize 8031 K3 motherboard.";
                return false;
            }
            b->setAuthenticDac(authDac);
            b->setVintageDrift(settings_.rt.vintageDrift);
            b->loadCartridgeBank(cartBankTones, hasCartHarmonics ? &cartHarmonics : nullptr);
            b->seedInternalBank(activeBankTones, &activeHarmonics, curSlot);
            b->applyPatchImmediate(curPatch, curSlot);
        }
        rtHwBoardCtrl_.fill(HwBoardCtrlState{});
        clearHwRoutingRt(true);
        const int syncSamples = static_cast<int>(0.05 * sampleRate_);
        for (int bi = 1; bi < kNumHwBoards; ++bi)
            rtHwBoardTailSamples_[static_cast<size_t>(bi)] = syncSamples;
        rtLastFwTone_ = boards_[0]->currentFirmwareToneNumber();
    }

    {
        std::lock_guard<std::mutex> mLock(metaMutex_);
        savedRomPath_ = sourcePath;
        romFirmwareStr_ = set.hasAllFiveAuthenticChips()
            ? juce::String("HW 8031 5-ROM")
            : juce::String("HW 8031 3-ROM");
        romCrcStr_ = "6P-16:" + juce::String(k3::formatHex32(set.os6P16Info.crc32))
                   + " 6P-09:" + juce::String(k3::formatHex32(set.wave6P09Info.crc32))
                   + " 6P-10:" + juce::String(k3::formatHex32(set.wave6P10Info.crc32));
        romShaStr_ = juce::String(set.os6P16Info.sha256).substring(0, 24) + "...";
        romWarningStr_ = juce::String(set.warning);
    }

    romLoaded_.store(true, std::memory_order_release);
    publishSnapshotRt(true);
    outMsg = "Loaded K3 Hardware ROMs (" + juce::String(set.firmwareRevision) + ").";
    return true;
}

void OpenAMK3Processor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/) {
    sampleRate_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0) ? sampleRate : 48000.0;
    rtDeferredMidi_.ensureSize(8192);
    rtDeferredMidi_.clear();
    clearActiveNoteMapRt();
    clearHwRoutingRt(true);
    rtHeldLo_ = 0u;
    rtHeldHi_ = 0u;
    rtScopeDecim_ = 0;
    standalone_.prepare(sampleRate_);
    standalone_.setPatch(buildPatchFromApvts());
    standalone_.setAdditiveHarmonics(currentAdditiveHarmonics());

    analogUnison_.prepare(sampleRate_);
    postFx_.prepare(sampleRate_);
    limiter_.prepare(sampleRate_);

    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        for (auto& b : boards_) {
            if (b)
                b->setSampleRate(sampleRate_);
        }
    }
    pushRtSettings();
    updateReportedLatency();
}

void OpenAMK3Processor::releaseResources() {}

bool OpenAMK3Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void OpenAMK3Processor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ignoreUnused(midiMessages);
    buffer.clear();
    rtDeferredMidi_.clear();
    UiCmd dropped;
    while (uiQueue_.pop(dropped)) {}
    if (!bypassReleased_) {
        bypassReleased_ = true;
        standalone_.allSoundOff();
        analogUnison_.reset();
        postFx_.reset();
        limiter_.reset();
        {
            std::unique_lock<std::mutex> lock(boardMutex_, std::try_to_lock);
            if (lock.owns_lock() && boards_[0] && boards_[0]->hasRom()) {
                for (auto& b : boards_)
                    b->panic();
            }
        }
        rtHeldLo_ = 0u;
        rtHeldHi_ = 0u;
        clearActiveNoteMapRt();
        clearHwRoutingRt(true);
        publishSnapshotRt(false);
    }
}

void OpenAMK3Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    bypassReleased_ = false;

    const auto rts = rtSettingsBuf_.read();
    const bool wantRom = romLoaded_.load(std::memory_order_acquire);
    std::unique_lock<std::mutex> boardLock(boardMutex_, std::defer_lock);
    if (wantRom && !boardLock.try_lock()) {
        int retry = 0;
        while (retry < 8) {
            int spin = 0;
            while (spin < 64) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
                _mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
                __asm__ __volatile__("yield" ::: "memory");
#endif
                ++spin;
            }
            if (boardLock.try_lock())
                break;
            ++retry;
        }
        // Defer MIDI and output silence on lock miss so ROM mode never falls back to standalone DSP for one block.
        if (!boardLock.owns_lock()) {
            buffer.clear();
            if (rtDeferredMidi_.getNumEvents() < 1024)
                rtDeferredMidi_.addEvents(midiMessages, 0, -1, 0);
            midiMessages.clear();
            return;
        }
    }
    const bool romReady = wantRom && boards_[0] != nullptr && boards_[0]->hasRom();

    const double tuneRatio = (rts.masterTuneA4Hz / 440.0) * std::pow(2.0, rts.masterTuneCents / 1200.0);
    const bool authDac = (authenticDacRaw_ == nullptr)
        ? rts.authenticDac
        : (midiCc_.valueFor(authenticDacRaw_) >= 0.5f);
    const int maxPoly = (rts.polyphonyLimit > 0)
        ? std::clamp(rts.polyphonyLimit, 1, kMaxTotalVoices)
        : kMaxTotalVoices;

    if (mtsClient_.hasMaster()) {
        for (int n = 0; n < 128; ++n) {
            const double h = mtsClient_.noteToHz(n);
            rtMtsHz_[static_cast<size_t>(n)] = (h > 1.0 && std::isfinite(h))
                ? h
                : (440.0 * std::exp2((double(n) - 69.0) / 12.0));
        }
        standalone_.setNoteFrequencyTable(&rtMtsHz_);
    } else if (hasCustomTuning_.load(std::memory_order_acquire)) {
        standalone_.setNoteFrequencyTable(&rtTuningHzBuf_.read());
    } else {
        standalone_.setNoteFrequencyTable(nullptr);
    }

    standalone_.setMasterTuneRatio(tuneRatio);
    standalone_.setPitchBendRangeOverride(rts.pitchBendRangeOverride);
    standalone_.setAuthenticDac(authDac);
    standalone_.setVintageDrift(rts.vintageDrift);
    standalone_.setVoiceSpread(rts.voiceSpread);
    standalone_.setMaxPolyphony(maxPoly);

    if (romReady) {
        for (auto& b : boards_) {
            b->setMasterTuneRatio(tuneRatio);
            b->setAuthenticDac(authDac);
            b->setVintageDrift(rts.vintageDrift);
        }
    }

    // SUITE-007: Always drain UI commands and MIDI even on zero-sample blocks!
    drainUiCommandsRt(romReady, maxPoly);
    if (!rtDeferredMidi_.isEmpty()) {
        processIncomingMidiRt(rtDeferredMidi_, romReady, rts, maxPoly);
        rtDeferredMidi_.clear();
    }
    processIncomingMidiRt(midiMessages, romReady, rts, maxPoly);
    midiMessages.clear();

    const auto curCcRev = midiCc_.revision();
    if (curCcRev != rtLastCcRev_) {
        rtLastCcRev_ = curCcRev;
        auto sp = standalone_.patch();
        for (size_t i = 0u; i < specs_.size(); ++i) {
            const int mappedVal = std::clamp(static_cast<int>(std::lround(midiCc_.valueFor(rawParams_[i]))),
                                             specs_[i].minVal, specs_[i].maxVal);
            if (k3::getNativeParamValue(sp, specs_[i].k3ParamNum) != mappedVal) {
                k3::setNativeParamValue(sp, specs_[i].k3ParamNum, mappedVal);
                if (romReady) {
                    for (auto& b : boards_)
                        b->queueHostParamChange(specs_[i].k3ParamNum, mappedVal);
                }
            }
        }
        standalone_.setPatch(sp);
    }

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0) {
        publishSnapshotRt(romReady);
        return;
    }

    const int numChannels = buffer.getNumChannels();
    if (numChannels <= 0)
        return;

    float* outL = buffer.getWritePointer(0);
    float* outR = (numChannels > 1) ? buffer.getWritePointer(1) : outL;

    if (romReady) {
        std::array<bool, kNumHwBoards> runBoard{true, false, false, false};
        for (int b = 1; b < kNumHwBoards; ++b) {
            const size_t bi = static_cast<size_t>(b);
            const bool hasHeld = (rtHwBoardHeld_[bi] > 0)
                              || (rtHwBoardSusLo_[bi] != 0u)
                              || (rtHwBoardSusHi_[bi] != 0u);
            const bool hasVoices = (boards_[bi]->activeVoiceCount() > 0);
            const bool hasPending = boards_[bi]->hasPendingControlWork();
            if (hasHeld || hasVoices || hasPending) {
                const int hold = (hasHeld || hasVoices)
                    ? static_cast<int>(0.25 * sampleRate_)
                    : static_cast<int>(0.05 * sampleRate_);
                rtHwBoardTailSamples_[bi] = std::max(rtHwBoardTailSamples_[bi], hold);
            }
            if (rtHwBoardTailSamples_[bi] > 0) {
                runBoard[bi] = true;
                rtHwBoardTailSamples_[bi] = std::max(0, rtHwBoardTailSamples_[bi] - numSamples);
            }
        }

        if (numChannels > 1) {
            boards_[0]->renderAudio(outL, outR, numSamples);
            std::array<float, 256> secL{}, secR{};
            for (int b = 1; b < kNumHwBoards; ++b) {
                const size_t bi = static_cast<size_t>(b);
                if (!runBoard[bi])
                    continue;
                int done = 0;
                while (done < numSamples) {
                    const int chunk = std::min(256, numSamples - done);
                    boards_[bi]->renderAudio(secL.data(), secR.data(), chunk);
                    for (int i = 0; i < chunk; ++i) {
                        outL[done + i] += secL[static_cast<size_t>(i)];
                        outR[done + i] += secR[static_cast<size_t>(i)];
                    }
                    done += chunk;
                }
                boards_[bi]->popMidiTx(nullptr, 512u);
            }
        } else {
            // Stack-chunked mono folddown (zero heap allocation)
            int done = 0;
            std::array<float, 256> tmpL{}, tmpR{}, secL{}, secR{};
            while (done < numSamples) {
                const int chunk = std::min(256, numSamples - done);
                boards_[0]->renderAudio(tmpL.data(), tmpR.data(), chunk);
                for (int b = 1; b < kNumHwBoards; ++b) {
                    const size_t bi = static_cast<size_t>(b);
                    if (!runBoard[bi])
                        continue;
                    boards_[bi]->renderAudio(secL.data(), secR.data(), chunk);
                    for (int i = 0; i < chunk; ++i) {
                        tmpL[static_cast<size_t>(i)] += secL[static_cast<size_t>(i)];
                        tmpR[static_cast<size_t>(i)] += secR[static_cast<size_t>(i)];
                    }
                }
                for (int i = 0; i < chunk; ++i)
                    outL[done + i] = 0.5f * (tmpL[static_cast<size_t>(i)] + tmpR[static_cast<size_t>(i)]);
                done += chunk;
            }
            for (int b = 1; b < kNumHwBoards; ++b) {
                if (runBoard[static_cast<size_t>(b)])
                    boards_[static_cast<size_t>(b)]->popMidiTx(nullptr, 512u);
            }
        }

        // Drain primary Board 0 8031 UART TX MIDI Out
        std::array<uint8_t, 512> txBytes{};
        const size_t nTx = boards_[0]->popMidiTx(txBytes.data(), txBytes.size());
        if (nTx > 0u && rts.midiOutEnabled)
            midiOutFramer_.pushBytesToMidiBuffer(txBytes.data(), nTx, 0, midiMessages);

        const int fwTone = boards_[0]->currentFirmwareToneNumber();
        if (fwTone != rtLastFwTone_ && fwTone >= 1 && fwTone <= 50) {
            rtLastFwTone_ = fwTone;
            pendingMidiBankMsb_.store(-1, std::memory_order_relaxed);
            pendingMidiBankLsb_.store(-1, std::memory_order_relaxed);
            pendingMidiProgram_.store(fwTone - 1, std::memory_order_release);
        }
    } else {
        if (numChannels > 1) {
            standalone_.render(outL, outR, numSamples);
        } else {
            int done = 0;
            std::array<float, 256> tmpL{}, tmpR{};
            while (done < numSamples) {
                const int chunk = std::min(256, numSamples - done);
                standalone_.render(tmpL.data(), tmpR.data(), chunk);
                for (int i = 0; i < chunk; ++i)
                    outL[done + i] = 0.5f * (tmpL[static_cast<size_t>(i)] + tmpR[static_cast<size_t>(i)]);
                done += chunk;
            }
        }
    }

    // Front-panel Volume fader (smoothed, 0.85 default = 1.0x unity gain)
    const float targetPanelVol = (masterVolRaw_ != nullptr)
        ? std::clamp(midiCc_.valueFor(masterVolRaw_) / 0.85f, 0.0f, 1.18f)
        : 1.0f;
    for (int i = 0; i < numSamples; ++i) {
        rtPanelVolSmooth_ += 0.008f * (targetPanelVol - rtPanelVolSmooth_);
        outL[i] *= rtPanelVolSmooth_;
        if (numChannels > 1)
            outR[i] *= rtPanelVolSmooth_;
    }

    // Analog Unison Ensemble (2..12 voices, ZDF low-end center anchor)
    const auto unisonParams = unisonRefs_.readWithCc(midiCc_);
    analogUnison_.process(outL, outR, numSamples, unisonParams);

    // Optional studio Post-FX Rack (bypassed by default)
    double hostBpm = 120.0;
    if (auto* ph = getPlayHead()) {
        if (const auto pos = ph->getPosition()) {
            if (const auto bpmOpt = pos->getBpm())
                hostBpm = *bpmOpt;
        }
    }
    postFx_.process(outL, outR, numSamples, rts.postFx, hostBpm);

    // Output Safety Limiter & Master Trim
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(rts.limiterMode, rts.zeroLatencyMode));
    limiter_.setMasterVolumeDb(rts.masterVolumeDb);
    limiter_.setCeilingDb(rts.limiterCeilingDb);
    limiter_.process(outL, outR, numSamples);

    // Standalone metronome & WAV recorder tap
    auto& bridge = suite::StandaloneAudioBridge::instance();
    bridge.mixMetronomeIfEnabled(outL, outR, numSamples, sampleRate_);
    const float* tapChans[2] = {outL, outR};
    bridge.tapAudioBlock(tapChans, numChannels > 1 ? 2 : 1, numSamples);

    // Capture oscilloscope ring buffer (decimate by 2 at >= 44.1 kHz so 256 samples shows ~2 full bass/mid cycles)
    if (!freezeScopeForShot_) {
        const int decim = (sampleRate_ >= 88000.0) ? 4 : ((sampleRate_ >= 40000.0) ? 2 : 1);
        for (int i = 0; i < numSamples; ++i) {
            if ((rtScopeDecim_++ % decim) != 0)
                continue;
            const float mono = (numChannels > 1) ? (0.5f * (outL[i] + outR[i])) : outL[i];
            rtScopeRing_[static_cast<size_t>(rtScopeWritePos_)] = std::clamp(mono, -1.6f, 1.6f);
            rtScopeWritePos_ = (rtScopeWritePos_ + 1) & 255;
        }
    }

    if (rtMidiActivityHold_ > 0)
        --rtMidiActivityHold_;

    publishSnapshotRt(romReady);
}

void OpenAMK3Processor::clearHwRoutingRt(bool clearTails) noexcept {
    for (auto& chMap : rtHwNoteBoard_)
        chMap.fill(-1);
    rtHwBoardHeld_.fill(0);
    rtHwBoardSusLo_.fill(0u);
    rtHwBoardSusHi_.fill(0u);
    rtHwNextBoardCursor_ = 0;
    rtHwSustainDown_ = false;
    for (auto& ctrl : rtHwBoardCtrl_)
        ctrl.sustainDown = false;
    if (clearTails)
        rtHwBoardTailSamples_.fill(0);
}

void OpenAMK3Processor::sendHwCtrlToAwakeRt(uint8_t status, uint8_t data1, uint8_t data2) noexcept {
    const uint8_t hi = status & 0xF0u;
    for (int b = 0; b < kNumHwBoards; ++b) {
        const size_t bi = static_cast<size_t>(b);
        const bool awake = (b == 0)
                        || (rtHwBoardTailSamples_[bi] > 0)
                        || (rtHwBoardHeld_[bi] > 0)
                        || (rtHwBoardSusLo_[bi] != 0u)
                        || (rtHwBoardSusHi_[bi] != 0u)
                        || (boards_[bi]->activeVoiceCount() > 0);
        if (!awake)
            continue;
        boards_[bi]->sendMidiShort(status, data1, data2);
        auto& ctrl = rtHwBoardCtrl_[bi];
        if (hi == 0xE0u)
            ctrl.pitchBend14 = int(data1 & 0x7Fu) | (int(data2 & 0x7Fu) << 7);
        else if (hi == 0xD0u)
            ctrl.chanPressure7 = int(data1 & 0x7Fu);
        else if (hi == 0xB0u && data1 == 1u)
            ctrl.modWheel7 = int(data2 & 0x7Fu);
        else if (hi == 0xB0u && data1 == 7u)
            ctrl.volumeCc7 = int(data2 & 0x7Fu);
        else if (hi == 0xB0u && data1 == 64u)
            ctrl.sustainDown = (data2 >= 64u);
    }
}

void OpenAMK3Processor::sendHwNoteOnRt(int chSlot, uint8_t chBits, int note, int vel, int maxPoly) noexcept {
    const size_t c = static_cast<size_t>(std::clamp(chSlot, 0, 16));
    const size_t n = static_cast<size_t>(std::clamp(note, 0, 127));

    const int prevBoard = rtHwNoteBoard_[c][n];
    if (prevBoard >= 0 && prevBoard < kNumHwBoards) {
        const size_t pbi = static_cast<size_t>(prevBoard);
        boards_[pbi]->sendMidiShort(static_cast<uint8_t>(0x80u | chBits), static_cast<uint8_t>(n), 0u);
        rtHwBoardHeld_[pbi] = std::max(0, rtHwBoardHeld_[pbi] - 1);
        rtHwNoteBoard_[c][n] = -1;
    }

    const bool mono = standalone_.patch().monoMode || boards_[0]->isSoloMonoMode();
    int chosen = 0;
    if (!mono) {
        const int maxBoards = std::clamp(
            (maxPoly + k3::K3Board::kNumVoices - 1) / k3::K3Board::kNumVoices,
            1, kNumHwBoards);
        auto boardLoad = [this](int b) noexcept -> int {
            const size_t idx = static_cast<size_t>(b);
            const int sus = std::popcount(rtHwBoardSusLo_[idx]) + std::popcount(rtHwBoardSusHi_[idx]);
            return std::max(rtHwBoardHeld_[idx] + sus, boards_[idx]->activeVoiceCount());
        };

        // Keep single-board CPU for <= 6 voices; spill to least-busy secondary board above 6.
        if (boardLoad(0) >= k3::K3Board::kNumVoices) {
            int freeBoard = -1;
            int bestFreeLoad = k3::K3Board::kNumVoices;
            for (int b = 1; b < maxBoards; ++b) {
                const int ld = boardLoad(b);
                if (ld < k3::K3Board::kNumVoices && ld < bestFreeLoad) {
                    bestFreeLoad = ld;
                    freeBoard = b;
                }
            }
            if (freeBoard >= 0) {
                chosen = freeBoard;
            } else {
                int bestLoad = INT_MAX;
                for (int step = 0; step < maxBoards; ++step) {
                    const int b = (rtHwNextBoardCursor_ + step) % maxBoards;
                    const int ld = boardLoad(b);
                    if (ld < bestLoad) {
                        bestLoad = ld;
                        chosen = b;
                    }
                }
                rtHwNextBoardCursor_ = (chosen + 1) % maxBoards;
            }
        }
    }

    const size_t bi = static_cast<size_t>(chosen);
    if (chosen > 0) {
        auto& ctrl = rtHwBoardCtrl_[bi];
        if (ctrl.pitchBend14 != rtPitchBend14_) {
            ctrl.pitchBend14 = rtPitchBend14_;
            boards_[bi]->sendMidiShort(static_cast<uint8_t>(0xE0u | chBits),
                                       static_cast<uint8_t>(rtPitchBend14_ & 0x7F),
                                       static_cast<uint8_t>((rtPitchBend14_ >> 7) & 0x7F));
        }
        if (ctrl.modWheel7 != rtModWheel7_) {
            ctrl.modWheel7 = rtModWheel7_;
            boards_[bi]->sendMidiShort(static_cast<uint8_t>(0xB0u | chBits),
                                       1u, static_cast<uint8_t>(rtModWheel7_));
        }
        if (ctrl.chanPressure7 != rtChanPressure7_) {
            ctrl.chanPressure7 = rtChanPressure7_;
            boards_[bi]->sendMidiShort(static_cast<uint8_t>(0xD0u | chBits),
                                       static_cast<uint8_t>(rtChanPressure7_), 0u);
        }
        if (ctrl.volumeCc7 != rtVolumeCc7_) {
            ctrl.volumeCc7 = rtVolumeCc7_;
            boards_[bi]->sendMidiShort(static_cast<uint8_t>(0xB0u | chBits),
                                       7u, static_cast<uint8_t>(rtVolumeCc7_));
        }
        if (ctrl.sustainDown != rtHwSustainDown_) {
            ctrl.sustainDown = rtHwSustainDown_;
            boards_[bi]->sendMidiShort(static_cast<uint8_t>(0xB0u | chBits),
                                       64u, rtHwSustainDown_ ? 127u : 0u);
        }
        rtHwBoardTailSamples_[bi] = std::max(rtHwBoardTailSamples_[bi], static_cast<int>(0.25 * sampleRate_));
    }

    if (n < 64u) rtHwBoardSusLo_[bi] &= ~(1ULL << n);
    else         rtHwBoardSusHi_[bi] &= ~(1ULL << (n - 64u));

    rtHwNoteBoard_[c][n] = static_cast<int8_t>(chosen);
    ++rtHwBoardHeld_[bi];
    boards_[bi]->sendMidiShort(static_cast<uint8_t>(0x90u | chBits),
                               static_cast<uint8_t>(n),
                               static_cast<uint8_t>(std::clamp(vel, 1, 127)));
}

void OpenAMK3Processor::sendHwNoteOffRt(int chSlot, uint8_t chBits, int note) noexcept {
    const size_t c = static_cast<size_t>(std::clamp(chSlot, 0, 16));
    const size_t n = static_cast<size_t>(std::clamp(note, 0, 127));
    const int owner = rtHwNoteBoard_[c][n];
    rtHwNoteBoard_[c][n] = -1;
    if (owner < 0 || owner >= kNumHwBoards)
        return;

    const size_t bi = static_cast<size_t>(owner);
    rtHwBoardHeld_[bi] = std::max(0, rtHwBoardHeld_[bi] - 1);
    if (rtHwSustainDown_) {
        if (n < 64u) rtHwBoardSusLo_[bi] |= (1ULL << n);
        else         rtHwBoardSusHi_[bi] |= (1ULL << (n - 64u));
    }
    if (owner > 0)
        rtHwBoardTailSamples_[bi] = std::max(rtHwBoardTailSamples_[bi], static_cast<int>(0.25 * sampleRate_));
    boards_[bi]->sendMidiShort(static_cast<uint8_t>(0x80u | chBits), static_cast<uint8_t>(n), 0u);
}

void OpenAMK3Processor::drainUiCommandsRt(bool romReady, int maxPoly) noexcept {
    UiCmd cmd;
    while (uiQueue_.pop(cmd)) {
        switch (cmd.type) {
            case UiCmd::Type::Switch:
                if (romReady)
                    boards_[0]->setPanelSwitch(cmd.a, cmd.b != 0u);
                break;
            case UiCmd::Type::AlphaDial:
                if (romReady)
                    boards_[0]->stepAlphaDial(static_cast<int>(cmd.v16));
                break;
            case UiCmd::Type::NoteOn: {
                const int note = std::clamp<int>(cmd.a, 0, 127);
                const int vel = std::clamp<int>(cmd.b, 1, 127);
                updateHeldMaskRt(note, true);
                standalone_.noteOn(note, vel);
                if (romReady)
                    sendHwNoteOnRt(16, 0u, note, vel, maxPoly);
                rtMidiActivityHold_ = 8;
                break;
            }
            case UiCmd::Type::NoteOff: {
                const int note = std::clamp<int>(cmd.a, 0, 127);
                updateHeldMaskRt(note, false);
                standalone_.noteOff(note);
                if (romReady)
                    sendHwNoteOffRt(16, 0u, note);
                break;
            }
            case UiCmd::Type::PolyAt: {
                const int note = std::clamp<int>(cmd.a, 0, 127);
                const int press = std::clamp<int>(cmd.b, 0, 127);
                standalone_.setPolyPressure7(note, press);
                if (romReady) {
                    const int owner = rtHwNoteBoard_[16u][static_cast<size_t>(note)];
                    const size_t bi = (owner >= 0 && owner < kNumHwBoards) ? static_cast<size_t>(owner) : 0u;
                    boards_[bi]->sendMidiShort(0xD0u, static_cast<uint8_t>(press), 0u);
                    rtHwBoardCtrl_[bi].chanPressure7 = press;
                }
                break;
            }
            case UiCmd::Type::ChanAt: {
                const int press = std::clamp<int>(cmd.a, 0, 127);
                rtChanPressure7_ = press;
                standalone_.setChannelPressure7(press);
                if (romReady)
                    sendHwCtrlToAwakeRt(0xD0u, static_cast<uint8_t>(press), 0u);
                break;
            }
            case UiCmd::Type::PitchBend: {
                const int pb = std::clamp<int>(cmd.v16, 0, 16383);
                rtPitchBend14_ = pb;
                standalone_.setPitchBend14(pb);
                if (romReady)
                    sendHwCtrlToAwakeRt(0xE0u, static_cast<uint8_t>(pb & 0x7F), static_cast<uint8_t>((pb >> 7) & 0x7F));
                break;
            }
            case UiCmd::Type::ModWheel: {
                const int mw = std::clamp<int>(cmd.a, 0, 127);
                rtModWheel7_ = mw;
                standalone_.setModWheel7(mw);
                if (romReady)
                    sendHwCtrlToAwakeRt(0xB0u, 1u, static_cast<uint8_t>(mw));
                break;
            }
            case UiCmd::Type::Sustain: {
                const bool down = (cmd.a != 0u);
                rtHwSustainDown_ = down;
                standalone_.setSustainPedal(down);
                if (romReady) {
                    sendHwCtrlToAwakeRt(0xB0u, 64u, down ? 127u : 0u);
                    if (!down) {
                        rtHwBoardSusLo_.fill(0u);
                        rtHwBoardSusHi_.fill(0u);
                    }
                }
                break;
            }
            case UiCmd::Type::Panic: {
                rtHeldLo_ = 0u;
                rtHeldHi_ = 0u;
                clearActiveNoteMapRt();
                clearHwRoutingRt(true);
                standalone_.allSoundOff();
                if (romReady) {
                    for (auto& b : boards_)
                        b->panic();
                }
                break;
            }
            case UiCmd::Type::ApplyPatch: {
                const auto p = k3::unpackTone(cmd.raw);
                standalone_.setPatch(p);
                if (romReady) {
                    for (auto& b : boards_)
                        b->applyPatchImmediate(p, static_cast<int>(cmd.v16));
                }
                break;
            }
            case UiCmd::Type::SetParam: {
                auto p = standalone_.patch();
                k3::setNativeParamValue(p, static_cast<int>(cmd.a), static_cast<int>(cmd.v16));
                standalone_.setPatch(p);
                if (romReady) {
                    for (auto& b : boards_)
                        b->queueHostParamChange(static_cast<int>(cmd.a), static_cast<int>(cmd.v16));
                }
                break;
            }
        }
    }
}

void OpenAMK3Processor::processIncomingMidiRt(const juce::MidiBuffer& midi,
                                              bool romReady,
                                              const suite::RtSettings& rts,
                                              int maxPoly) noexcept
{
    const auto scaleType = static_cast<suite::ScaleLockType>(std::clamp(rts.scaleLockType, 0, 11));

    for (const auto metadata : midi) {
        const auto msg = metadata.getMessage();
        const uint8_t* raw = msg.getRawData();
        const int rawLen = msg.getRawDataSize();
        if (raw == nullptr || rawLen <= 0)
            continue;

        rtMidiActivityHold_ = 8;

        if (msg.isSysEx()) {
            if (romReady) {
                for (auto& b : boards_)
                    b->sendMidiBytes(raw, static_cast<size_t>(rawLen));
            }
            // Also mirror valid Single Parameter / Single Tone / Additive SysEx into standalone_
            k3::ParsedSysex parsed;
            if (k3::parseK3Sysex(raw, static_cast<size_t>(rawLen), parsed)) {
                if (parsed.hasSingleTone)
                    standalone_.setPatch(k3::unpackTone(parsed.singleTone));
                if (parsed.hasAdditiveWave)
                    standalone_.setAdditiveHarmonics(parsed.additiveHarmonics);
            } else if (rawLen == 10 && raw[0] == 0xF0u && raw[1] == 0x40u && raw[3] == 0x10u) {
                const int pNum = raw[6];
                const uint8_t enc = static_cast<uint8_t>(((raw[7] & 0x0Fu) << 4) | (raw[8] & 0x0Fu));
                int val = static_cast<int>(enc & 0x7Fu);
                if (pNum == 4 || pNum == 6 || pNum == 8 || pNum == 9 || pNum == 37 || pNum == 38)
                    val = ((enc & 0x80u) != 0u) ? -static_cast<int>(enc & 0x3Fu) : static_cast<int>(enc & 0x3Fu);
                auto sp = standalone_.patch();
                k3::setNativeParamValue(sp, pNum, val);
                standalone_.setPatch(sp);
            }
            continue;
        }

        if (rts.midiChannelFilter > 0 && msg.getChannel() > 0 && msg.getChannel() != rts.midiChannelFilter)
            continue;

        const int chIdx = std::clamp(msg.getChannel() - 1, 0, 15);
        const uint8_t chBits = static_cast<uint8_t>(chIdx & 0x0F);

        if (msg.isNoteOn()) {
            const int rawNote = std::clamp(msg.getNoteNumber(), 0, 127);
            const int prevMapped = rtActiveNoteMap_[static_cast<size_t>(chIdx)][static_cast<size_t>(rawNote)];
            if (prevMapped >= 0) {
                updateHeldMaskRt(prevMapped, false);
                standalone_.noteOff(prevMapped);
                if (romReady)
                    sendHwNoteOffRt(chIdx, chBits, prevMapped);
            }
            const int note = suite::applyScaleLock(rawNote, rts.scaleLockRoot, scaleType);
            const int vel = suite::shapeVelocity127(msg.getVelocity(), rts.velocityCurve);
            rtActiveNoteMap_[static_cast<size_t>(chIdx)][static_cast<size_t>(rawNote)] = static_cast<int8_t>(note);
            updateHeldMaskRt(note, true);
            standalone_.noteOn(note, vel);
            if (romReady)
                sendHwNoteOnRt(chIdx, chBits, note, vel, maxPoly);
        } else if (msg.isNoteOff()) {
            const int rawNote = std::clamp(msg.getNoteNumber(), 0, 127);
            const int stored = rtActiveNoteMap_[static_cast<size_t>(chIdx)][static_cast<size_t>(rawNote)];
            rtActiveNoteMap_[static_cast<size_t>(chIdx)][static_cast<size_t>(rawNote)] = -1;
            const int note = (stored >= 0) ? stored : suite::applyScaleLock(rawNote, rts.scaleLockRoot, scaleType);
            updateHeldMaskRt(note, false);
            standalone_.noteOff(note);
            if (romReady)
                sendHwNoteOffRt(chIdx, chBits, note);
        } else if (msg.isPitchWheel()) {
            const int pb = msg.getPitchWheelValue();
            rtPitchBend14_ = pb;
            standalone_.setPitchBend14(pb);
            if (romReady)
                sendHwCtrlToAwakeRt(static_cast<uint8_t>(0xE0 | chBits),
                                    static_cast<uint8_t>(pb & 0x7F),
                                    static_cast<uint8_t>((pb >> 7) & 0x7F));
        } else if (msg.isChannelPressure()) {
            const float shaped = suite::shapeCurve01(static_cast<float>(msg.getChannelPressureValue()) / 127.0f,
                                                     rts.aftertouchCurve);
            const int press = std::clamp(static_cast<int>(std::lround(shaped * 127.0f)), 0, 127);
            rtChanPressure7_ = press;
            standalone_.setChannelPressure7(press);
            if (romReady)
                sendHwCtrlToAwakeRt(static_cast<uint8_t>(0xD0 | chBits),
                                    static_cast<uint8_t>(press),
                                    0u);
        } else if (msg.isAftertouch()) {
            const int rawNote = std::clamp(msg.getNoteNumber(), 0, 127);
            const int stored = rtActiveNoteMap_[static_cast<size_t>(chIdx)][static_cast<size_t>(rawNote)];
            const int note = (stored >= 0) ? stored : suite::applyScaleLock(rawNote, rts.scaleLockRoot, scaleType);
            const float shaped = suite::shapeCurve01(static_cast<float>(msg.getAfterTouchValue()) / 127.0f,
                                                     rts.aftertouchCurve);
            const int press = std::clamp(static_cast<int>(std::lround(shaped * 127.0f)), 0, 127);
            standalone_.setPolyPressure7(note, press);
            if (romReady) {
                const int owner = rtHwNoteBoard_[static_cast<size_t>(chIdx)][static_cast<size_t>(note)];
                const size_t bi = (owner >= 0 && owner < kNumHwBoards) ? static_cast<size_t>(owner) : 0u;
                boards_[bi]->sendMidiShort(static_cast<uint8_t>(0xD0 | chBits), static_cast<uint8_t>(press), 0u);
                rtHwBoardCtrl_[bi].chanPressure7 = press;
            }
        } else if (msg.isController()) {
            const int cc = msg.getControllerNumber();
            const int val = msg.getControllerValue();

            if (cc == 120) {
                rtHeldLo_ = 0u;
                rtHeldHi_ = 0u;
                clearActiveNoteMapRt();
                clearHwRoutingRt(true);
                standalone_.allSoundOff();
                if (romReady) {
                    for (auto& b : boards_)
                        b->sendMidiShort(0xB0u, 120u, 0u);
                }
                continue;
            }
            if (cc == 123) {
                rtHeldLo_ = 0u;
                rtHeldHi_ = 0u;
                clearActiveNoteMapRt();
                clearHwRoutingRt(false);
                standalone_.allNotesOff();
                if (romReady) {
                    for (auto& b : boards_)
                        b->sendMidiShort(0xB0u, 123u, 0u);
                }
                continue;
            }

            const bool ccConsumed = (cc < 120) && midiCc_.applyCc(cc, val);
            if (ccConsumed) {
                rtLastCcRev_ = midiCc_.revision();
                auto sp = standalone_.patch();
                for (size_t i = 0u; i < specs_.size(); ++i) {
                    const int mappedVal = std::clamp(static_cast<int>(std::lround(midiCc_.valueFor(rawParams_[i]))),
                                                     specs_[i].minVal, specs_[i].maxVal);
                    if (k3::getNativeParamValue(sp, specs_[i].k3ParamNum) != mappedVal) {
                        k3::setNativeParamValue(sp, specs_[i].k3ParamNum, mappedVal);
                        if (romReady) {
                            for (auto& b : boards_)
                                b->queueHostParamChange(specs_[i].k3ParamNum, mappedVal);
                        }
                    }
                }
                standalone_.setPatch(sp);
            }

            if (cc == 0) {
                if (!ccConsumed)
                    rtBankMsb_ = val;
                continue;
            }
            if (cc == 32) {
                if (!ccConsumed)
                    rtBankLsb_ = val;
                continue;
            }
            if (cc == 64) {
                if (!ccConsumed) {
                    const bool down = rts.sustainInverted ? (val < 64) : (val >= 64);
                    rtHwSustainDown_ = down;
                    standalone_.setSustainPedal(down);
                    if (romReady) {
                        sendHwCtrlToAwakeRt(0xB0u, 64u, down ? 127u : 0u);
                        if (!down) {
                            rtHwBoardSusLo_.fill(0u);
                            rtHwBoardSusHi_.fill(0u);
                        }
                    }
                }
                continue;
            }
            if (cc == 1) {
                rtModWheel7_ = val;
                standalone_.setModWheel7(val);
            }
            if (cc == 7) {
                rtVolumeCc7_ = val;
                standalone_.setVolumeCc7(val);
            }

            if (romReady) {
                const uint8_t ccStatus = static_cast<uint8_t>(0xB0 | ((msg.getChannel() - 1) & 0x0F));
                if (cc == 1 || cc == 7) {
                    sendHwCtrlToAwakeRt(ccStatus, static_cast<uint8_t>(cc), static_cast<uint8_t>(val));
                } else if (cc == 65) {
                    for (auto& b : boards_)
                        b->sendMidiShort(ccStatus, static_cast<uint8_t>(cc), static_cast<uint8_t>(val));
                } else {
                    boards_[0]->sendMidiShort(ccStatus, static_cast<uint8_t>(cc), static_cast<uint8_t>(val));
                }
            }
        } else if (msg.isProgramChange() && !rts.ignoreProgramChange) {
            const int pc = std::clamp(msg.getProgramChangeNumber(), 0, k3::kTonesPerBank - 1);
            pendingMidiBankMsb_.store(rtBankMsb_, std::memory_order_relaxed);
            pendingMidiBankLsb_.store(rtBankLsb_, std::memory_order_relaxed);
            pendingMidiProgram_.store(pc, std::memory_order_release);
            if (romReady) {
                const uint8_t pcStatus = static_cast<uint8_t>(0xC0 | ((msg.getChannel() - 1) & 0x0F));
                for (auto& b : boards_)
                    b->sendMidiShort(pcStatus, static_cast<uint8_t>(pc), 0u);
            }
        }
    }
}

void OpenAMK3Processor::updateHeldMaskRt(int note, bool down) noexcept {
    if (note < 0 || note > 127)
        return;
    if (note < 64) {
        const uint64_t bit = (1ULL << note);
        if (down) rtHeldLo_ |= bit; else rtHeldLo_ &= ~bit;
    } else {
        const uint64_t bit = (1ULL << (note - 64));
        if (down) rtHeldHi_ |= bit; else rtHeldHi_ &= ~bit;
    }
}

void OpenAMK3Processor::formatLedDisplays(UiSnapshot& snap,
                                          const k3::K3Patch& p,
                                          int slot0to49,
                                          int paramNum) const noexcept
{
    const int clampedSlot = std::clamp(slot0to49, 0, 49);
    const char bankPrefix = snap.cartridgeMode ? 'C' : 'I';
    std::snprintf(snap.leftLedChars.data(), snap.leftLedChars.size(), "%c-%02d", bankPrefix, clampedSlot + 1);

    const int val = k3::getNativeParamValue(p, paramNum);
    snap.activeParamValue = val;
    const int dispNum = (paramNum == 101) ? 3 : ((paramNum == 102) ? 5 : std::clamp(paramNum, 1, 39));

    if (paramNum == 101 || paramNum == 102) {
        std::snprintf(snap.rightLedChars.data(), snap.rightLedChars.size(),
                      "%02d  %s", dispNum, (val != 0) ? "On" : "OF");
    } else if (paramNum == 2) {
        static constexpr const char* kFoot[3] = {"16", " 8", " 4"};
        std::snprintf(snap.rightLedChars.data(), snap.rightLedChars.size(),
                      "%02d  %s", dispNum, kFoot[std::clamp(val, 0, 2)]);
    } else if (val < 0) {
        std::snprintf(snap.rightLedChars.data(), snap.rightLedChars.size(),
                      "%02d -%02d", dispNum, std::abs(val));
    } else {
        std::snprintf(snap.rightLedChars.data(), snap.rightLedChars.size(),
                      "%02d  %02d", dispNum, std::clamp(val, 0, 99));
    }
}

void OpenAMK3Processor::publishSnapshotRt(bool romReady) noexcept {
    auto& snap = snapshotBuf_.writeSlot();

    snap.romLoaded = romLoaded_.load(std::memory_order_acquire);
    snap.cartridgeMode = cartridgeSelected_.load(std::memory_order_acquire);
    snap.authenticDac = (authenticDacRaw_ == nullptr)
        || (midiCc_.valueFor(authenticDacRaw_) >= 0.5f);
    snap.additiveExpanded = additiveExpanded_.load(std::memory_order_acquire);
    snap.keybedVisible = keybedVisible_.load(std::memory_order_acquire);
    snap.midiActivity = (rtMidiActivityHold_ > 0);

    const k3::K3Patch livePatch = romReady ? boards_[0]->readEditBufferPatch() : standalone_.patch();
    snap.patch = livePatch;

    const int slotIdx = std::clamp(currentPatchIdx_.load(std::memory_order_acquire), 0, 49);
    snap.activeSlot0to49 = slotIdx;
    const int pNum = activeParamNum_.load(std::memory_order_acquire);
    snap.activeParamNum = pNum;
    formatLedDisplays(snap, livePatch, slotIdx, pNum);

    if (romReady) {
        std::array<float, 6> mergedLevels{};
        int totalActive = 0;
        for (const auto& b : boards_) {
            const auto lv = b->voiceLevels();
            for (size_t v = 0u; v < 6u; ++v)
                mergedLevels[v] = std::max(mergedLevels[v], lv[v]);
            totalActive += b->activeVoiceCount();
        }
        snap.voiceLevels = mergedLevels;
        snap.activeVoices = totalActive;
    } else {
        snap.voiceLevels = standalone_.hardwareVoiceLevels();
        snap.activeVoices = standalone_.activeVoiceCount();
    }

    snap.peakL = limiter_.peakL();
    snap.peakR = limiter_.peakR();
    snap.limiterGrDb = limiter_.gainReductionDb();
    snap.limiterClipped = limiter_.clipped();
    snap.panelVolume01 = (masterVolRaw_ != nullptr) ? midiCc_.valueFor(masterVolRaw_) : 0.85f;

    for (int i = 0; i < 256; ++i)
        snap.scope[static_cast<size_t>(i)] = rtScopeRing_[static_cast<size_t>((rtScopeWritePos_ + i) & 255)];

    standalone_.getWavePreview128(livePatch.osc1Wave, snap.osc1WavePreview);
    standalone_.getWavePreview128(livePatch.osc2Wave, snap.osc2WavePreview);
    standalone_.getWavePreview128(32, snap.additiveWavePreview);
    snap.harmonics = standalone_.additiveHarmonics();

    snap.heldNotesLo = rtHeldLo_;
    snap.heldNotesHi = rtHeldHi_;
    snap.pitchBend14 = rtPitchBend14_;
    snap.modWheel7 = rtModWheel7_;

    {
        std::unique_lock<std::mutex> bLock(bankMutex_, std::try_to_lock);
        if (bLock.owns_lock()) {
            copyTruncated(snap.patchName, sizeof(snap.patchName), currentPatchName_);
            if (const auto* b = findBank(currentBankId_))
                copyTruncated(snap.bankName, sizeof(snap.bankName), b->name);
        }
    }
    {
        std::unique_lock<std::mutex> mLock(metaMutex_, std::try_to_lock);
        if (mLock.owns_lock())
            copyTruncated(snap.romStatusText, sizeof(snap.romStatusText), romFirmwareStr_);
    }

    snapshotBuf_.publish();
}

void OpenAMK3Processor::parameterChanged(const juce::String& paramID, float newValue) {
    if (suppressParamListener_.load(std::memory_order_acquire))
        return;

    if (paramID == k3_params::kAuthenticDacId) {
        const bool on = (newValue >= 0.5f);
        settings_.rt.authenticDac = on;
        pushRtSettings();
        return;
    }

    const auto* spec = k3_params::findSpecById(paramID);
    if (spec == nullptr)
        return;

    const int intVal = std::clamp(static_cast<int>(std::lround(newValue)), spec->minVal, spec->maxVal);
    activeParamNum_.store(spec->k3ParamNum, std::memory_order_release);
    patchDirty_.store(true, std::memory_order_release);

    UiCmd cmd;
    cmd.type = UiCmd::Type::SetParam;
    cmd.a = static_cast<uint8_t>(spec->k3ParamNum);
    cmd.v16 = static_cast<int16_t>(intVal);
    if (!uiQueue_.push(cmd)) {
        // Fallback direct update when offline / audio thread idle
        auto p = standalone_.patch();
        k3::setNativeParamValue(p, spec->k3ParamNum, intVal);
        standalone_.setPatch(p);
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_)
                b->queueHostParamChange(spec->k3ParamNum, intVal);
        }
    }

    if (lastSession_)
        lastSession_->markDirty();
}

k3::K3Patch OpenAMK3Processor::buildPatchFromApvts() const noexcept {
    k3::K3Patch p = k3::makeInitPatch();
    for (size_t i = 0u; i < specs_.size(); ++i) {
        const float raw = (rawParams_[i] != nullptr) ? midiCc_.valueFor(rawParams_[i]) : float(specs_[i].defaultVal);
        const int v = std::clamp(static_cast<int>(std::lround(raw)), specs_[i].minVal, specs_[i].maxVal);
        k3::setNativeParamValue(p, specs_[i].k3ParamNum, v);
    }
    p.paramCursor = static_cast<uint8_t>(std::clamp(activeParamNum_.load(std::memory_order_acquire), 1, 39));
    return p;
}

void OpenAMK3Processor::syncApvtsFromPatch(const k3::K3Patch& p) {
    suppressParamListener_.store(true, std::memory_order_release);
    for (const auto& s : specs_) {
        if (midiCc_.isLocked(s.id))
            continue;
        if (auto* param = apvts_.getParameter(s.id)) {
            const int v = k3::getNativeParamValue(p, s.k3ParamNum);
            const float norm = std::clamp(param->convertTo0to1(static_cast<float>(v)), 0.0f, 1.0f);
            param->setValueNotifyingHost(norm);
        }
    }
    suppressParamListener_.store(false, std::memory_order_release);
}

void OpenAMK3Processor::selectBankPatch(const juce::String& bankId, int slotIdx) {
    const int clampedSlot = std::clamp(slotIdx, 0, k3::kTonesPerBank - 1);
    k3::RawTone raw{};
    juce::String patchTitle;
    bool foundBank = false;
    std::array<k3::RawTone, k3::kTonesPerBank> bankTones{};
    k3::AdditiveHarmonics bankHarmonics{};
    bool hasBankHarmonics = false;
    bool bankChanged = false;
    bool isCartBank = false;

    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        const auto* sb = findBank(bankId);
        if (sb == nullptr && !banks_.empty())
            sb = &banks_.front();
        if (sb != nullptr) {
            foundBank = true;
            bankChanged = (currentBankId_ != sb->id);
            currentBankId_ = sb->id;
            isCartBank = (sb->id == kBankAlanMB || sb->kind == suite::BankKind::Cartridge);
            if (isCartBank)
                lastCartridgeBankId_ = sb->id;
            else
                lastInternalBankId_ = sb->id;
            raw = sb->tones[static_cast<size_t>(clampedSlot)];
            patchTitle = sb->names[static_cast<size_t>(clampedSlot)];
            cleanSlotRaw_ = raw;
            currentPatchName_ = patchTitle;
            bankTones = sb->tones;
            if (sb->hasHarmonics) {
                currentHarmonics_ = sb->harmonics;
                bankHarmonics = sb->harmonics;
                hasBankHarmonics = true;
            }
        }
    }
    if (!foundBank)
        return;

    cartridgeSelected_.store(isCartBank, std::memory_order_release);
    currentPatchIdx_.store(clampedSlot, std::memory_order_release);
    patchDirty_.store(false, std::memory_order_release);

    k3::K3Patch unpacked = k3::unpackTone(raw, patchTitle.toRawUTF8());
    // Respect locked parameters across preset changes
    const auto prevPatch = buildPatchFromApvts();
    for (const auto& s : specs_) {
        if (midiCc_.isLocked(s.id))
            k3::setNativeParamValue(unpacked, s.k3ParamNum, k3::getNativeParamValue(prevPatch, s.k3ParamNum));
    }

    syncApvtsFromPatch(unpacked);
    standalone_.setPatch(unpacked);
    if (hasBankHarmonics)
        standalone_.setAdditiveHarmonics(bankHarmonics);

    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_) {
                if (bankChanged)
                    b->seedInternalBank(bankTones, hasBankHarmonics ? &bankHarmonics : nullptr, clampedSlot);
                else if (hasBankHarmonics)
                    b->setAdditiveHarmonics(bankHarmonics, true);
                b->applyPatchImmediate(unpacked, clampedSlot);
            }
            rtLastFwTone_ = clampedSlot + 1;
        }
    }

    patchManager_.recordRecent(currentBankId_ + "::" + juce::String(clampedSlot));
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
    updateHostDisplay(ChangeDetails{}.withProgramChanged(true));
    if (lastSession_)
        lastSession_->markDirty();
}

void OpenAMK3Processor::selectHardwareBankTone(int bankAtoE0to4, int tone0to9) {
    const int slot = std::clamp(bankAtoE0to4, 0, 4) * 10 + std::clamp(tone0to9, 0, 9);
    selectBankPatch(currentBankId(), slot);
}

void OpenAMK3Processor::setCartridgeSelected(bool useCart) {
    juce::String targetBankId;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        targetBankId = useCart ? lastCartridgeBankId_ : lastInternalBankId_;
        if (findBank(targetBankId) == nullptr)
            targetBankId = useCart ? kBankAlanMB : kBankAlanMA;
    }
    cartridgeSelected_.store(useCart, std::memory_order_release);
    selectBankPatch(targetBankId, currentPatchIdx_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::stepPatch(int delta) {
    const int cur = currentPatchIdx_.load(std::memory_order_acquire);
    const int next = ((cur + delta) % k3::kTonesPerBank + k3::kTonesPerBank) % k3::kTonesPerBank;
    selectBankPatch(currentBankId(), next);
    pushUndoSnapshot("patch");
}

void OpenAMK3Processor::loadInitPatch() {
    auto initP = k3::makeInitPatch();
    syncApvtsFromPatch(initP);
    standalone_.setPatch(initP);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_)
                b->applyPatchImmediate(initP, -1);
        }
    }
    {
        std::lock_guard<std::mutex> bLock(bankMutex_);
        currentPatchName_ = "Init Hybrid";
    }
    patchDirty_.store(true, std::memory_order_release);
    pushUndoSnapshot("init");
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::loadMutatedPatch(float amount01) {
    const float amt = std::clamp(amount01, 0.05f, 1.0f);
    juce::Random rng;
    auto p = buildPatchFromApvts();
    for (const auto& s : specs_) {
        if (midiCc_.isLocked(s.id) || s.k3ParamNum == 5 || s.k3ParamNum == 19 || s.k3ParamNum == 102)
            continue;
        if (rng.nextFloat() > 0.65f)
            continue;
        const int cur = k3::getNativeParamValue(p, s.k3ParamNum);
        const int span = std::max(1, static_cast<int>(std::lround((s.maxVal - s.minVal) * 0.35f * amt)));
        const int mutated = std::clamp(cur + rng.nextInt(juce::Range<int>(-span, span + 1)), s.minVal, s.maxVal);
        k3::setNativeParamValue(p, s.k3ParamNum, mutated);
    }
    syncApvtsFromPatch(p);
    standalone_.setPatch(p);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_)
                b->applyPatchImmediate(p, -1);
        }
    }
    patchDirty_.store(true, std::memory_order_release);
    pushUndoSnapshot("mutate");
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::revertCurrentPatch() {
    k3::RawTone raw{};
    juce::String name;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        raw = cleanSlotRaw_;
        name = currentPatchName_;
    }
    const auto p = k3::unpackTone(raw, name.toRawUTF8());
    syncApvtsFromPatch(p);
    standalone_.setPatch(p);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            const int curSlot = currentPatchIdx_.load(std::memory_order_acquire);
            for (auto& b : boards_)
                b->applyPatchImmediate(p, curSlot);
        }
    }
    patchDirty_.store(false, std::memory_order_release);
    pushUndoSnapshot("revert");
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

bool OpenAMK3Processor::saveCurrentPatchToUserBank(const juce::String& patchName,
                                                   const juce::String& category,
                                                   bool createNewSlot,
                                                   const juce::String& preferredBankId)
{
    const auto curPatch = buildPatchFromApvts();
    const auto packed = k3::packTone(curPatch);
    const auto harmonics = currentAdditiveHarmonics();

    const auto root = userBanksRoot();
    root.createDirectory();

    juce::File targetFile;
    std::array<k3::RawTone, k3::kTonesPerBank> tonesToSave{};
    std::array<juce::String, k3::kTonesPerBank> namesToSave{};
    int targetSlot = std::clamp(currentPatchIdx_.load(std::memory_order_acquire), 0, k3::kTonesPerBank - 1);
    juce::String formattedTitle;

    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        StoredBank* userBank = nullptr;
        if (preferredBankId.isNotEmpty()) {
            if (auto* pref = findBankMut(preferredBankId)) {
                if (!pref->readOnly && pref->kind == suite::BankKind::User)
                    userBank = pref;
            }
        }
        if (userBank == nullptr && !createNewSlot) {
            if (auto* cur = findBankMut(currentBankId_)) {
                if (!cur->readOnly && cur->kind == suite::BankKind::User)
                    userBank = cur;
            }
        }
        if (userBank == nullptr) {
            for (auto& b : banks_) {
                if (!b.readOnly && b.kind == suite::BankKind::User) {
                    userBank = &b;
                    break;
                }
            }
        }

        if (userBank == nullptr) {
            targetFile = root.getChildFile("User_Bank.syx");
            tonesToSave.fill(k3::packTone(k3::makeInitPatch()));
            for (int i = 0; i < k3::kTonesPerBank; ++i)
                namesToSave[static_cast<size_t>(i)] = formatNumberedPatchName(i, "User Hybrid");
            targetSlot = 0;
        } else {
            targetFile = (userBank->sourceFile != juce::File())
                ? userBank->sourceFile
                : root.getChildFile(suite::WavDragButton::sanitizeExportStem(userBank->name, "User_Bank") + ".syx");
            tonesToSave = userBank->tones;
            namesToSave = userBank->names;
            if (createNewSlot || userBank->id != currentBankId_) {
                int chosen = -1;
                const int startIdx = (userBank->id == currentBankId_)
                    ? ((targetSlot + 1) % k3::kTonesPerBank)
                    : 0;
                for (int step = 0; step < k3::kTonesPerBank; ++step) {
                    const int cand = (startIdx + step) % k3::kTonesPerBank;
                    if (isDefaultUserSlotName(namesToSave[static_cast<size_t>(cand)])) {
                        chosen = cand;
                        break;
                    }
                }
                targetSlot = (chosen >= 0) ? chosen : startIdx;
            }
        }

        formattedTitle = formatNumberedPatchName(targetSlot, patchName.isEmpty() ? currentPatchName_ : patchName);
        tonesToSave[static_cast<size_t>(targetSlot)] = packed;
        namesToSave[static_cast<size_t>(targetSlot)] = formattedTitle;
    }

    targetFile.getParentDirectory().createDirectory();
    const auto syx = k3::buildBankSysex(tonesToSave, &harmonics, false, 0);
    const bool wroteOk = targetFile.replaceWithData(syx.data(), syx.size());
    writeSidecarNamesFile(targetFile, namesToSave);

    rescanUserBanks();
    juce::String targetBankId;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        for (const auto& b : banks_) {
            if (b.sourceFile == targetFile) {
                targetBankId = b.id;
                break;
            }
        }
        if (targetBankId.isNotEmpty()) {
            currentBankId_ = targetBankId;
            lastInternalBankId_ = targetBankId;
        }
        currentPatchName_ = formattedTitle;
        cleanSlotRaw_ = packed;
    }

    cartridgeSelected_.store(false, std::memory_order_release);
    currentPatchIdx_.store(targetSlot, std::memory_order_release);
    patchDirty_.store(false, std::memory_order_release);

    if (targetBankId.isNotEmpty() && category.isNotEmpty() && category != "All") {
        const auto uri = targetBankId + "::" + juce::String(targetSlot);
        auto meta = patchManager_.metadataFor(uri);
        meta.customCategory = category;
        patchManager_.setMetadata(uri, meta);
    }
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
    return wroteOk;
}

void OpenAMK3Processor::createUserBank(const juce::String& bankName) {
    const auto stem = suite::WavDragButton::sanitizeExportStem(bankName, "User Bank");
    const auto root = userBanksRoot();
    root.createDirectory();
    auto dst = root.getChildFile(stem + ".syx");
    if (dst.existsAsFile())
        dst = root.getNonexistentChildFile(stem, ".syx", true);

    std::array<k3::RawTone, k3::kTonesPerBank> tones{};
    std::array<juce::String, k3::kTonesPerBank> names{};
    tones.fill(k3::packTone(k3::makeInitPatch()));
    for (int i = 0; i < k3::kTonesPerBank; ++i)
        names[static_cast<size_t>(i)] = formatNumberedPatchName(i, "User Hybrid");

    const auto harms = k3::makeDefaultAdditiveHarmonics();
    const auto syx = k3::buildBankSysex(tones, &harms, false, 0);
    dst.replaceWithData(syx.data(), syx.size());
    writeSidecarNamesFile(dst, names);

    rescanUserBanks();
    juce::String newId;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        for (const auto& b : banks_) {
            if (b.sourceFile == dst) {
                newId = b.id;
                break;
            }
        }
    }
    if (newId.isNotEmpty())
        selectBankPatch(newId, 0);
}

void OpenAMK3Processor::renameUserBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = newName.trim();
    if (clean.isEmpty())
        return;

    juce::File oldFile;
    std::array<k3::RawTone, k3::kTonesPerBank> tones{};
    std::array<juce::String, k3::kTonesPerBank> names{};
    k3::AdditiveHarmonics harms{};
    bool hasHarms = false;
    bool wasCurrent = false;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        const auto* b = findBank(bankId);
        if (b == nullptr || b->readOnly || b->kind != suite::BankKind::User)
            return;
        oldFile = b->sourceFile;
        tones = b->tones;
        names = b->names;
        harms = b->harmonics;
        hasHarms = b->hasHarmonics;
        wasCurrent = (currentBankId_ == bankId);
    }

    const auto root = oldFile.existsAsFile() ? oldFile.getParentDirectory() : userBanksRoot();
    root.createDirectory();
    const auto newFile = root.getChildFile(suite::WavDragButton::sanitizeExportStem(clean, "User Bank") + ".syx");
    const auto syx = k3::buildBankSysex(tones, hasHarms ? &harms : nullptr, false, 0);
    if (newFile.replaceWithData(syx.data(), syx.size())) {
        writeSidecarNamesFile(newFile, names);
        if (oldFile.existsAsFile() && oldFile != newFile) {
            oldFile.deleteFile();
            sidecarNamesFileFor(oldFile).deleteFile();
        }
    }

    rescanUserBanks();
    if (wasCurrent) {
        std::lock_guard<std::mutex> lock(bankMutex_);
        for (const auto& b : banks_) {
            if (b.sourceFile == newFile) {
                currentBankId_ = b.id;
                lastInternalBankId_ = b.id;
                break;
            }
        }
    }
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::duplicateUserBank(const juce::String& bankId) {
    std::array<k3::RawTone, k3::kTonesPerBank> tones{};
    std::array<juce::String, k3::kTonesPerBank> names{};
    k3::AdditiveHarmonics harms{};
    bool hasHarms = false;
    juce::String baseName;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        const auto* b = findBank(bankId);
        if (b == nullptr)
            return;
        tones = b->tones;
        names = b->names;
        harms = b->harmonics;
        hasHarms = b->hasHarmonics;
        baseName = b->name + " Copy";
    }

    const auto root = userBanksRoot();
    root.createDirectory();
    const auto stem = suite::WavDragButton::sanitizeExportStem(baseName, "User Bank Copy");
    auto dst = root.getChildFile(stem + ".syx");
    if (dst.existsAsFile())
        dst = root.getNonexistentChildFile(stem, ".syx", true);

    const auto syx = k3::buildBankSysex(tones, hasHarms ? &harms : nullptr, false, 0);
    dst.replaceWithData(syx.data(), syx.size());
    writeSidecarNamesFile(dst, names);
    rescanUserBanks();
}

void OpenAMK3Processor::deleteUserBank(const juce::String& bankId) {
    juce::File oldFile;
    bool wasCurrent = false;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        const auto* b = findBank(bankId);
        if (b == nullptr || b->readOnly || b->kind != suite::BankKind::User)
            return;
        oldFile = b->sourceFile;
        wasCurrent = (currentBankId_ == bankId);
    }

    if (oldFile.existsAsFile()) {
        oldFile.deleteFile();
        sidecarNamesFileFor(oldFile).deleteFile();
    }

    rescanUserBanks();
    if (wasCurrent)
        selectBankPatch(kBankAlanMA, 0);
}

void OpenAMK3Processor::renameUserPatch(const juce::String& bankId, int slotIndex, const juce::String& newName) {
    if (slotIndex < 0 || slotIndex >= k3::kTonesPerBank || newName.trim().isEmpty())
        return;

    juce::File syxFile;
    std::array<juce::String, k3::kTonesPerBank> names{};
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        auto* b = findBankMut(bankId);
        if (b == nullptr || b->readOnly)
            return;
        const auto formatted = formatNumberedPatchName(slotIndex, newName);
        b->names[static_cast<size_t>(slotIndex)] = formatted;
        if (currentBankId_ == bankId && currentPatchIdx_.load(std::memory_order_acquire) == slotIndex)
            currentPatchName_ = formatted;
        syxFile = b->sourceFile;
        names = b->names;
    }
    writeSidecarNamesFile(syxFile, names);
    rebuildPatchManager();
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::duplicateUserPatch(const juce::String& bankId, int slotIndex) {
    if (slotIndex < 0 || slotIndex >= k3::kTonesPerBank)
        return;

    juce::File syxFile;
    std::array<k3::RawTone, k3::kTonesPerBank> tones{};
    std::array<juce::String, k3::kTonesPerBank> names{};
    k3::AdditiveHarmonics harms{};
    bool hasHarms = false;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        auto* b = findBankMut(bankId);
        if (b == nullptr || b->readOnly)
            return;
        int dstSlot = (slotIndex + 1) % k3::kTonesPerBank;
        for (int step = 0; step < k3::kTonesPerBank; ++step) {
            const int cand = (slotIndex + 1 + step) % k3::kTonesPerBank;
            if (isDefaultUserSlotName(b->names[static_cast<size_t>(cand)])) {
                dstSlot = cand;
                break;
            }
        }
        b->tones[static_cast<size_t>(dstSlot)] = b->tones[static_cast<size_t>(slotIndex)];
        b->names[static_cast<size_t>(dstSlot)] = formatNumberedPatchName(
            dstSlot, stripLeadingSlotNumber(b->names[static_cast<size_t>(slotIndex)]) + " Copy");
        syxFile = b->sourceFile;
        tones = b->tones;
        names = b->names;
        harms = b->harmonics;
        hasHarms = b->hasHarmonics;
    }
    if (syxFile != juce::File()) {
        const auto syx = k3::buildBankSysex(tones, hasHarms ? &harms : nullptr, false, 0);
        syxFile.replaceWithData(syx.data(), syx.size());
        writeSidecarNamesFile(syxFile, names);
    }
    rebuildPatchManager();
}

void OpenAMK3Processor::deleteUserPatch(const juce::String& bankId, int slotIndex) {
    if (slotIndex < 0 || slotIndex >= k3::kTonesPerBank)
        return;

    juce::File syxFile;
    std::array<k3::RawTone, k3::kTonesPerBank> tones{};
    std::array<juce::String, k3::kTonesPerBank> names{};
    k3::AdditiveHarmonics harms{};
    bool hasHarms = false;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        auto* b = findBankMut(bankId);
        if (b == nullptr || b->readOnly)
            return;
        b->tones[static_cast<size_t>(slotIndex)] = k3::packTone(k3::makeInitPatch());
        b->names[static_cast<size_t>(slotIndex)] = formatNumberedPatchName(slotIndex, "User Hybrid");
        if (currentBankId_ == bankId && currentPatchIdx_.load(std::memory_order_acquire) == slotIndex) {
            currentPatchName_ = b->names[static_cast<size_t>(slotIndex)];
            cleanSlotRaw_ = b->tones[static_cast<size_t>(slotIndex)];
        }
        syxFile = b->sourceFile;
        tones = b->tones;
        names = b->names;
        harms = b->harmonics;
        hasHarms = b->hasHarmonics;
    }
    if (syxFile != juce::File()) {
        const auto syx = k3::buildBankSysex(tones, hasHarms ? &harms : nullptr, false, 0);
        syxFile.replaceWithData(syx.data(), syx.size());
        writeSidecarNamesFile(syxFile, names);
    }
    rebuildPatchManager();
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::copyPatchToClipboard() {
    clipboardPatch_ = buildPatchFromApvts();
    clipboardHarmonics_ = currentAdditiveHarmonics();
    clipboardPatchName_ = stripLeadingSlotNumber(currentDisplayPatchName());
    hasClipboardPatch_ = true;
}

void OpenAMK3Processor::pastePatchFromClipboard() {
    if (!hasClipboardPatch_)
        return;
    pushUndoSnapshot("paste_before");
    syncApvtsFromPatch(clipboardPatch_);
    standalone_.setPatch(clipboardPatch_);
    setAllAdditiveHarmonics(clipboardHarmonics_, false);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            const int curSlot = currentPatchIdx_.load(std::memory_order_acquire);
            for (auto& b : boards_)
                b->applyPatchImmediate(clipboardPatch_, curSlot);
        }
    }
    if (clipboardPatchName_.isNotEmpty()) {
        std::lock_guard<std::mutex> bLock(bankMutex_);
        currentPatchName_ = formatNumberedPatchName(currentPatchIdx_.load(std::memory_order_acquire), clipboardPatchName_);
    }
    patchDirty_.store(true, std::memory_order_release);
    pushUndoSnapshot("paste_after");
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::setAdditiveHarmonic(int harmonicIndex0to127, uint8_t level0to31, bool pushUndo) {
    if (harmonicIndex0to127 < 0 || harmonicIndex0to127 >= static_cast<int>(k3::kNumAdditiveHarmonics))
        return;
    const uint8_t clamped = std::min<uint8_t>(level0to31, 31u);
    k3::AdditiveHarmonics copy{};
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        currentHarmonics_[static_cast<size_t>(harmonicIndex0to127)] = clamped;
        copy = currentHarmonics_;
    }
    standalone_.setAdditiveHarmonics(copy);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_)
                b->setAdditiveHarmonics(copy, true);
        }
    }
    patchDirty_.store(true, std::memory_order_release);
    if (pushUndo)
        pushUndoSnapshot("harmonic");
    if (lastSession_)
        lastSession_->markDirty();
}

void OpenAMK3Processor::setAllAdditiveHarmonics(const k3::AdditiveHarmonics& harmonics, bool pushUndo) {
    k3::AdditiveHarmonics sanitized{};
    for (size_t i = 0u; i < k3::kNumAdditiveHarmonics; ++i)
        sanitized[i] = std::min<uint8_t>(harmonics[i], 31u);

    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        currentHarmonics_ = sanitized;
    }
    standalone_.setAdditiveHarmonics(sanitized);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_)
                b->setAdditiveHarmonics(sanitized, true);
        }
    }
    patchDirty_.store(true, std::memory_order_release);
    if (pushUndo)
        pushUndoSnapshot("harmonics");
    if (lastSession_)
        lastSession_->markDirty();
}

void OpenAMK3Processor::applyAdditivePreset(k3::AdditivePreset preset) {
    setAllAdditiveHarmonics(k3::makeAdditivePreset(preset), true);
}

k3::AdditiveHarmonics OpenAMK3Processor::currentAdditiveHarmonics() const noexcept {
    std::lock_guard<std::mutex> lock(bankMutex_);
    return currentHarmonics_;
}

bool OpenAMK3Processor::importSysexFile(const juce::File& file, juce::String& outMessage, bool toCartridge) {
    if (!file.existsAsFile()) {
        outMessage = "SysEx file does not exist.";
        return false;
    }

    if (file.hasFileExtension(".zip")) {
        const auto tmp = patchManager_.zipCacheDirectory().getChildFile(
            "imp_" + juce::String::toHexString(static_cast<juce::int64>(file.getFullPathName().hashCode64())));
        std::vector<juce::File> extracted;
        suite::PatchBankManager::extractZipToFolder(file, tmp, extracted, ".syx;.names");
        const auto root = userBanksRoot();
        root.createDirectory();
        int imported = 0;
        juce::File lastSyx;
        for (const auto& ef : extracted) {
            if (ef.hasFileExtension(".names")) {
                ef.copyFileTo(root.getChildFile(ef.getFileName()));
                continue;
            }
            juce::MemoryBlock em;
            k3::ParsedSysex check;
            if (!ef.loadFileAsData(em) || !k3::parseK3Sysex(static_cast<const uint8_t*>(em.getData()), em.getSize(), check))
                continue;
            if (!check.hasBank && !check.hasSingleTone)
                continue;
            const auto dst = root.getChildFile(ef.getFileName());
            if (ef.copyFileTo(dst)) {
                lastSyx = dst;
                ++imported;
            }
        }
        if (imported > 0) {
            rescanUserBanks();
            juce::String targetId;
            {
                std::lock_guard<std::mutex> lock(bankMutex_);
                for (const auto& b : banks_) {
                    if (b.sourceFile == lastSyx) {
                        targetId = b.id;
                        break;
                    }
                }
            }
            if (targetId.isNotEmpty())
                selectBankPatch(targetId, 0);
            outMessage = "Imported " + juce::String(imported) + " K3 SysEx bank(s) from " + file.getFileName();
            return true;
        }
        outMessage = "No valid K3 .syx files found in archive.";
        return false;
    }

    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb) || mb.getSize() == 0u) {
        outMessage = "Could not read SysEx file.";
        return false;
    }

    k3::ParsedSysex parsed;
    if (!k3::parseK3Sysex(static_cast<const uint8_t*>(mb.getData()), mb.getSize(), parsed)
        || (!parsed.hasBank && !parsed.hasSingleTone && !parsed.hasAdditiveWave)) {
        outMessage = "File does not contain valid K3 / K3m SysEx messages.";
        return false;
    }

    if (parsed.hasAdditiveWave)
        setAllAdditiveHarmonics(parsed.additiveHarmonics, false);

    if (parsed.hasBank) {
        if (toCartridge || parsed.isCartridgeBank) {
            {
                std::lock_guard<std::mutex> lock(boardMutex_);
                for (auto& b : boards_) {
                    if (b)
                        b->loadCartridgeBank(parsed.bankTones, parsed.hasAdditiveWave ? &parsed.additiveHarmonics : nullptr);
                }
            }
            patchManager_.setCartridgePath("cart_a", file.getFullPathName());

            StoredBank imported;
            imported.id = "k3_cart_" + juce::String::toHexString(
                static_cast<juce::int64>(suite::fnv1a64(file.getFullPathName().toRawUTF8(),
                                                        file.getFullPathName().getNumBytesAsUTF8())));
            imported.name = file.getFileNameWithoutExtension();
            imported.kind = suite::BankKind::Cartridge;
            imported.readOnly = false;
            imported.sourceFile = file;
            imported.tones = parsed.bankTones;
            for (int i = 0; i < k3::kTonesPerBank; ++i) {
                const auto p = k3::unpackTone(imported.tones[static_cast<size_t>(i)]);
                imported.names[static_cast<size_t>(i)] = k3::inferDescriptivePatchName(p, i);
            }
            readSidecarNamesIfPresent(file, imported.names);
            if (parsed.hasAdditiveWave) {
                imported.harmonics = parsed.additiveHarmonics;
                imported.hasHarmonics = true;
            }
            const juce::String bankId = imported.id;
            {
                std::lock_guard<std::mutex> lock(bankMutex_);
                if (auto* existing = findBankMut(bankId))
                    *existing = std::move(imported);
                else
                    banks_.push_back(std::move(imported));
            }
            rebuildPatchManager();
            selectBankPatch(bankId, 0);
            pushUndoSnapshot("import_cart");
            outMessage = "Loaded 50-tone K3 cartridge: " + file.getFileName();
            return true;
        }

        // Persist imported user bank in userBanksRoot() so it survives restarts
        const auto root = userBanksRoot();
        root.createDirectory();
        const auto dst = root.getChildFile(file.getFileName());
        if (file != dst) {
            file.copyFileTo(dst);
            if (sidecarNamesFileFor(file).existsAsFile())
                sidecarNamesFileFor(file).copyFileTo(sidecarNamesFileFor(dst));
        }

        rescanUserBanks();
        juce::String bankId;
        {
            std::lock_guard<std::mutex> lock(bankMutex_);
            for (const auto& b : banks_) {
                if (b.sourceFile == dst) {
                    bankId = b.id;
                    break;
                }
            }
        }
        if (bankId.isNotEmpty())
            selectBankPatch(bankId, 0);
        pushUndoSnapshot("import_bank");
        outMessage = "Imported 50-tone K3 bank: " + file.getFileName();
        return true;
    }

    if (parsed.hasSingleTone) {
        const auto p = k3::unpackTone(parsed.singleTone);
        syncApvtsFromPatch(p);
        standalone_.setPatch(p);
        {
            std::lock_guard<std::mutex> lock(boardMutex_);
            if (boards_[0] && boards_[0]->hasRom()) {
                const int targetSlot = std::clamp(parsed.singleToneSlot % 50, 0, 49);
                for (auto& b : boards_)
                    b->applyPatchImmediate(p, targetSlot);
            }
        }
        {
            std::lock_guard<std::mutex> bLock(bankMutex_);
            currentPatchName_ = formatNumberedPatchName(currentPatchIdx_.load(), file.getFileNameWithoutExtension());
        }
        patchDirty_.store(true, std::memory_order_release);
        pushUndoSnapshot("import_tone");
        outMessage = "Imported K3 single tone: " + file.getFileName();
        return true;
    }

    outMessage = "Imported K3 User Additive Wave harmonics.";
    pushUndoSnapshot("import_wave");
    return true;
}

bool OpenAMK3Processor::exportCurrentPatchSysex(const juce::File& file) const {
    const auto raw = k3::packTone(buildPatchFromApvts());
    auto syx = k3::buildSingleToneSysex(raw, std::clamp(currentPatchIdx_.load(), 0, 49), 0);
    const auto waveSyx = k3::buildAdditiveWaveSysex(currentAdditiveHarmonics(), false, 0);
    syx.insert(syx.end(), waveSyx.begin(), waveSyx.end());
    file.getParentDirectory().createDirectory();
    return file.replaceWithData(syx.data(), syx.size());
}

bool OpenAMK3Processor::exportCurrentBankSysex(const juce::File& file) const {
    return exportBankByIdSysex(currentBankId(), file);
}

bool OpenAMK3Processor::exportBankByIdSysex(const juce::String& bankId, const juce::File& file) const {
    std::array<k3::RawTone, k3::kTonesPerBank> tones{};
    k3::AdditiveHarmonics harms = currentAdditiveHarmonics();
    bool isActiveBank = false;
    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        const auto* sb = findBank(bankId.isEmpty() ? currentBankId_ : bankId);
        if (sb != nullptr) {
            tones = sb->tones;
            if (sb->hasHarmonics)
                harms = sb->harmonics;
            isActiveBank = (sb->id == currentBankId_);
        } else {
            tones.fill(k3::packTone(buildPatchFromApvts()));
        }
    }
    if (isActiveBank) {
        const int curSlot = std::clamp(currentPatchIdx_.load(), 0, 49);
        tones[static_cast<size_t>(curSlot)] = k3::packTone(buildPatchFromApvts());
        harms = currentAdditiveHarmonics();
    }
    const auto syx = k3::buildBankSysex(tones, &harms, false, 0);
    file.getParentDirectory().createDirectory();
    return file.replaceWithData(syx.data(), syx.size());
}

bool OpenAMK3Processor::exportUserBanksZip(const juce::File& zipFile) const {
    std::vector<std::pair<juce::String, juce::File>> diskFiles;
    std::vector<std::pair<juce::String, juce::MemoryBlock>> memFiles;

    if (patchManager_.databaseFile().existsAsFile())
        diskFiles.emplace_back("patch-db.json", patchManager_.databaseFile());

    {
        std::lock_guard<std::mutex> lock(bankMutex_);
        for (const auto& b : banks_) {
            if (b.kind != suite::BankKind::User)
                continue;
            const auto legal = suite::WavDragButton::sanitizeExportStem(b.name, "User_Bank");
            const auto syx = k3::buildBankSysex(b.tones, b.hasHarmonics ? &b.harmonics : nullptr, false, 0);
            memFiles.emplace_back("UserBanks/" + legal + ".syx", juce::MemoryBlock(syx.data(), syx.size()));

            juce::StringArray lines;
            for (int i = 0; i < k3::kTonesPerBank; ++i)
                lines.add(stripLeadingSlotNumber(b.names[static_cast<size_t>(i)]));
            const auto namesTxt = lines.joinIntoString("\n") + "\n";
            memFiles.emplace_back("UserBanks/" + legal + ".names",
                                  juce::MemoryBlock(namesTxt.toRawUTF8(), static_cast<size_t>(namesTxt.getNumBytesAsUTF8())));
        }
        if (memFiles.empty()) {
            const auto raw = k3::packTone(buildPatchFromApvts());
            const auto syx = k3::buildSingleToneSysex(raw, std::clamp(currentPatchIdx_.load(), 0, 49), 0);
            const auto legal = suite::WavDragButton::sanitizeExportStem(currentPatchName_, "K3_Tone");
            memFiles.emplace_back("UserBanks/" + legal + ".syx", juce::MemoryBlock(syx.data(), syx.size()));
        }
    }
    return suite::PatchBankManager::writeZipPack(zipFile, diskFiles, memFiles);
}

bool OpenAMK3Processor::exportAdditiveWaveSysex(const juce::File& file) const {
    const auto syx = k3::buildAdditiveWaveSysex(currentAdditiveHarmonics(), true, 0);
    file.getParentDirectory().createDirectory();
    return file.replaceWithData(syx.data(), syx.size());
}

bool OpenAMK3Processor::backupSram(const juce::File& file) const {
    std::array<uint8_t, k3::K3Board::kNvramBackupSize> sram{};
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (!boards_[0] || !boards_[0]->hasRom())
            return false;
        sram = boards_[0]->backupSram();
    }
    file.getParentDirectory().createDirectory();
    return file.replaceWithData(sram.data(), sram.size());
}

bool OpenAMK3Processor::restoreSram(const juce::File& file) {
    juce::MemoryBlock mb;
    if (!file.existsAsFile() || !file.loadFileAsData(mb) || mb.getSize() != k3::K3Board::kNvramBackupSize)
        return false;

    k3::K3Patch restoredPatch{};
    k3::AdditiveHarmonics restoredHarm{};
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (!boards_[0] || !boards_[0]->hasRom())
            return false;
        for (auto& b : boards_) {
            if (!b->restoreSram(static_cast<const uint8_t*>(mb.getData()), mb.getSize()))
                return false;
        }
        restoredPatch = boards_[0]->readEditBufferPatch();
        restoredHarm = boards_[0]->readInternalAdditiveHarmonics();
    }
    syncApvtsFromPatch(restoredPatch);
    setAllAdditiveHarmonics(restoredHarm, true);
    return true;
}

juce::File OpenAMK3Processor::renderPreviewWavFile() {
    constexpr double kSr = 48000.0;
    constexpr int kNoteFrames = 40000;
    constexpr int kTailFrames = 16000;
    constexpr int kTotalFrames = kNoteFrames + kTailFrames;

    k3::K3StandaloneEngine previewEngine;
    previewEngine.prepare(kSr);
    previewEngine.setPatch(buildPatchFromApvts());
    previewEngine.setAdditiveHarmonics(currentAdditiveHarmonics());

    suite::AnalogUnisonEnsemble previewUnison;
    previewUnison.prepare(kSr);
    const auto unisonParams = unisonRefs_.readWithCc(midiCc_);

    juce::AudioBuffer<float> buf(2, kTotalFrames);
    buf.clear();
    float* outL = buf.getWritePointer(0);
    float* outR = buf.getWritePointer(1);

    const bool mono = previewEngine.patch().monoMode;
    static constexpr int kChord[4] = {60, 64, 67, 71};
    if (mono) {
        previewEngine.noteOn(60, 108);
    } else {
        for (int n : kChord)
            previewEngine.noteOn(n, 100);
    }

    previewEngine.render(outL, outR, kNoteFrames);
    for (int n : kChord)
        previewEngine.noteOff(n);
    previewEngine.render(outL + kNoteFrames, outR + kNoteFrames, kTailFrames);
    previewUnison.process(outL, outR, kTotalFrames, unisonParams);

    // Gentle normalize & short fade-out
    float peak = 0.01f;
    for (int i = 0; i < kTotalFrames; ++i)
        peak = std::max({peak, std::abs(outL[i]), std::abs(outR[i])});
    const float gain = std::min(1.8f, 0.88f / peak);
    const int fadeLen = 2400;
    for (int i = 0; i < kTotalFrames; ++i) {
        float env = gain;
        if (i >= kTotalFrames - fadeLen)
            env *= float(kTotalFrames - i) / float(fadeLen);
        outL[i] *= env;
        outR[i] *= env;
    }

    const auto safeName = suite::WavDragButton::sanitizeExportStem(currentDisplayPatchName(), "Preview");
    const auto outDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("OpenAM-K3-Previews");
    outDir.createDirectory();
    const auto wavFile = outDir.getChildFile("OpenAM-K3_" + safeName + ".wav");
    if (wavFile.existsAsFile())
        wavFile.deleteFile();

    std::unique_ptr<juce::OutputStream> stream(wavFile.createOutputStream());
    if (stream == nullptr)
        return {};
    juce::WavAudioFormat wavFmt;
    const auto opts = juce::AudioFormatWriterOptions()
                          .withSampleRate(kSr)
                          .withNumChannels(2)
                          .withBitsPerSample(24);
    auto writer = wavFmt.createWriterFor(stream, opts);
    if (writer == nullptr)
        return {};
    writer->writeFromAudioSampleBuffer(buf, 0, kTotalFrames);
    writer->flush();
    return wavFile;
}

void OpenAMK3Processor::sendUiSwitch(k3::K3Switch sw, bool pressed) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::Switch;
    cmd.a = static_cast<uint8_t>(sw);
    cmd.b = pressed ? 1u : 0u;
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::stepUiAlphaDial(int deltaSteps) noexcept {
    if (deltaSteps == 0)
        return;
    stepActiveParamValue(deltaSteps);
}

void OpenAMK3Processor::selectActiveParamCursor(int k3ParamNum) {
    if (k3_params::findSpecByK3Num(k3ParamNum) == nullptr)
        return;
    activeParamNum_.store(k3ParamNum, std::memory_order_release);
}

void OpenAMK3Processor::stepActiveParamValue(int delta) {
    if (delta == 0)
        return;
    const int pNum = activeParamNum_.load(std::memory_order_acquire);
    const auto* spec = k3_params::findSpecByK3Num(pNum);
    if (spec == nullptr || midiCc_.isLocked(spec->id))
        return;
    auto* param = apvts_.getParameter(spec->id);
    if (param == nullptr)
        return;
    const auto curPatch = buildPatchFromApvts();
    const int curVal = k3::getNativeParamValue(curPatch, pNum);
    const int nextVal = std::clamp(curVal + delta, spec->minVal, spec->maxVal);
    if (nextVal == curVal)
        return;
    param->beginChangeGesture();
    param->setValueNotifyingHost(std::clamp(param->convertTo0to1(static_cast<float>(nextVal)), 0.0f, 1.0f));
    param->endChangeGesture();
    pushUndoSnapshot(spec->id);
}

void OpenAMK3Processor::sendUiNoteOn(int midiNote, int velocity) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::NoteOn;
    cmd.a = static_cast<uint8_t>(std::clamp(midiNote, 0, 127));
    cmd.b = static_cast<uint8_t>(std::clamp(velocity, 1, 127));
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::sendUiNoteOff(int midiNote) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::NoteOff;
    cmd.a = static_cast<uint8_t>(std::clamp(midiNote, 0, 127));
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::sendUiPolyAftertouch(int midiNote, int pressure) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::PolyAt;
    cmd.a = static_cast<uint8_t>(std::clamp(midiNote, 0, 127));
    cmd.b = static_cast<uint8_t>(std::clamp(pressure, 0, 127));
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::sendUiChannelAftertouch(int pressure) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::ChanAt;
    cmd.a = static_cast<uint8_t>(std::clamp(pressure, 0, 127));
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::sendUiPitchBend(int value14) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::PitchBend;
    cmd.v16 = static_cast<int16_t>(std::clamp(value14, 0, 16383));
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::sendUiModWheel(int value7) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::ModWheel;
    cmd.a = static_cast<uint8_t>(std::clamp(value7, 0, 127));
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::sendUiSustain(bool down) noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::Sustain;
    cmd.a = down ? 1u : 0u;
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::triggerPanic() noexcept {
    UiCmd cmd;
    cmd.type = UiCmd::Type::Panic;
    uiQueue_.push(cmd);
}

void OpenAMK3Processor::setAdditiveExpanded(bool expanded) noexcept {
    additiveExpanded_.store(expanded, std::memory_order_release);
}

void OpenAMK3Processor::setKeybedVisible(bool visible) noexcept {
    keybedVisible_.store(visible, std::memory_order_release);
    settings_.keyboardVisible = visible;
}

void OpenAMK3Processor::clearActiveNoteMapRt() noexcept {
    for (auto& chMap : rtActiveNoteMap_)
        chMap.fill(-1);
}

void OpenAMK3Processor::rebuildCustomTuningTable() {
    // Keep base TuningTable normalized to A4=440.0, fineCents=0.0 so masterTuneRatio applies live smoothly!
    tuningTable_.resetTo12Tet(440.0, 0.0);
    bool loaded = false;
    if (settings_.tunFilePath.isNotEmpty()) {
        const juce::File f(settings_.tunFilePath);
        if (f.existsAsFile())
            loaded = tuningTable_.loadTunText(f.loadFileAsString().toStdString());
    } else if (settings_.sclFilePath.isNotEmpty()) {
        const juce::File sf(settings_.sclFilePath);
        if (sf.existsAsFile()) {
            std::string kbmText;
            if (settings_.kbmFilePath.isNotEmpty()) {
                const juce::File kf(settings_.kbmFilePath);
                if (kf.existsAsFile())
                    kbmText = kf.loadFileAsString().toStdString();
            }
            loaded = tuningTable_.loadSclText(sf.loadFileAsString().toStdString(), kbmText);
        }
    }
    auto& slot = rtTuningHzBuf_.writeSlot();
    for (int n = 0; n < 128; ++n)
        slot[static_cast<size_t>(n)] = tuningTable_.noteToHz(n);
    rtTuningHzBuf_.publish();
    hasCustomTuning_.store(loaded && tuningTable_.isCustomLoaded(), std::memory_order_release);
}

bool OpenAMK3Processor::loadScalaFile(const juce::File& file, juce::String& outError) {
    if (!file.existsAsFile()) {
        outError = "Scala file does not exist.";
        return false;
    }
    suite::TuningTable probe;
    std::string kbmText;
    if (settings_.kbmFilePath.isNotEmpty()) {
        const juce::File kf(settings_.kbmFilePath);
        if (kf.existsAsFile())
            kbmText = kf.loadFileAsString().toStdString();
    }
    if (!probe.loadSclText(file.loadFileAsString().toStdString(), kbmText)) {
        outError = "Invalid Scala (.scl) file.";
        return false;
    }
    settings_.sclFilePath = file.getFullPathName();
    settings_.tunFilePath.clear();
    rebuildCustomTuningTable();
    if (lastSession_)
        lastSession_->markDirty();
    return true;
}

bool OpenAMK3Processor::loadKbmFile(const juce::File& file, juce::String& outError) {
    if (!file.existsAsFile()) {
        outError = "Keyboard mapping (.kbm) file does not exist.";
        return false;
    }
    settings_.kbmFilePath = file.getFullPathName();
    if (settings_.sclFilePath.isNotEmpty()) {
        rebuildCustomTuningTable();
        if (!hasCustomTuning_.load(std::memory_order_acquire)) {
            outError = "Failed to apply .kbm with active .scl file.";
            return false;
        }
    }
    if (lastSession_)
        lastSession_->markDirty();
    return true;
}

bool OpenAMK3Processor::loadTunFile(const juce::File& file, juce::String& outError) {
    if (!file.existsAsFile()) {
        outError = "AnaMark (.tun) file does not exist.";
        return false;
    }
    suite::TuningTable probe;
    if (!probe.loadTunText(file.loadFileAsString().toStdString())) {
        outError = "Invalid AnaMark (.tun) file.";
        return false;
    }
    settings_.tunFilePath = file.getFullPathName();
    settings_.sclFilePath.clear();
    settings_.kbmFilePath.clear();
    rebuildCustomTuningTable();
    if (lastSession_)
        lastSession_->markDirty();
    return true;
}

void OpenAMK3Processor::resetTuningTo12Tet() {
    settings_.sclFilePath.clear();
    settings_.kbmFilePath.clear();
    settings_.tunFilePath.clear();
    rebuildCustomTuningTable();
    if (lastSession_)
        lastSession_->markDirty();
}

void OpenAMK3Processor::applyExtendedSettings(const suite::ExtendedSettings& s) {
    settings_ = s;
    keybedVisible_.store(settings_.keyboardVisible, std::memory_order_release);
    rebuildCustomTuningTable();
    if (auto* dacParam = apvts_.getParameter(k3_params::kAuthenticDacId)) {
        suppressParamListener_.store(true, std::memory_order_release);
        dacParam->setValueNotifyingHost(settings_.rt.authenticDac ? 1.0f : 0.0f);
        suppressParamListener_.store(false, std::memory_order_release);
    }
    pushRtSettings();
    updateReportedLatency();
    if (lastSession_)
        lastSession_->markDirty();
}

void OpenAMK3Processor::saveDefaultSettings() {
    settings_.saveDefaults(kPluginFolderName, settingsFile());
}

void OpenAMK3Processor::pushRtSettings() noexcept {
    rtSettingsBuf_.publish(settings_.rt);
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(settings_.rt.limiterMode, settings_.rt.zeroLatencyMode));
    limiter_.setMasterVolumeDb(settings_.rt.masterVolumeDb);
    limiter_.setCeilingDb(settings_.rt.limiterCeilingDb);
}

void OpenAMK3Processor::updateReportedLatency() {
    const auto effMode = suite::SafetyLimiter::effectiveMode(settings_.rt.limiterMode, settings_.rt.zeroLatencyMode);
    setLatencySamples(suite::SafetyLimiter::latencyForMode(effMode));
}

juce::MemoryBlock OpenAMK3Processor::capturePatchBlock() const {
    juce::XmlElement root("K3Snap");
    root.setAttribute("bankId", currentBankId());
    root.setAttribute("slot", currentPatchIdx_.load(std::memory_order_acquire));
    root.setAttribute("name", currentDisplayPatchName());
    const auto raw = k3::packTone(buildPatchFromApvts());
    root.setAttribute("toneHex", juce::String::toHexString(raw.data(), static_cast<int>(raw.size()), 0));
    const auto harms = currentAdditiveHarmonics();
    root.setAttribute("harmHex", juce::String::toHexString(harms.data(), static_cast<int>(harms.size()), 0));

    const auto text = root.toString(juce::XmlElement::TextFormat().withoutHeader());
    return juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8());
}

void OpenAMK3Processor::applyPatchBlock(const juce::MemoryBlock& mb) {
    if (mb.getSize() == 0u)
        return;
    const auto xmlStr = juce::String::fromUTF8(static_cast<const char*>(mb.getData()), static_cast<int>(mb.getSize()));
    auto xml = juce::XmlDocument::parse(xmlStr);
    if (xml == nullptr || !xml->hasTagName("K3Snap"))
        return;

    k3::RawTone raw = k3::packTone(k3::makeInitPatch());
    juce::MemoryBlock toneBytes;
    toneBytes.loadFromHexString(xml->getStringAttribute("toneHex"));
    if (toneBytes.getSize() == k3::kRawToneSize)
        std::memcpy(raw.data(), toneBytes.getData(), k3::kRawToneSize);

    juce::MemoryBlock harmBytes;
    harmBytes.loadFromHexString(xml->getStringAttribute("harmHex"));
    if (harmBytes.getSize() == k3::kNumAdditiveHarmonics) {
        k3::AdditiveHarmonics harms{};
        std::memcpy(harms.data(), harmBytes.getData(), k3::kNumAdditiveHarmonics);
        setAllAdditiveHarmonics(harms, false);
    }

    const auto p = k3::unpackTone(raw);
    syncApvtsFromPatch(p);
    standalone_.setPatch(p);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            const int targetSlot = xml->getIntAttribute("slot", 0);
            for (auto& b : boards_)
                b->applyPatchImmediate(p, targetSlot);
        }
    }
    {
        std::lock_guard<std::mutex> bLock(bankMutex_);
        const auto bid = xml->getStringAttribute("bankId");
        if (bid.isNotEmpty())
            currentBankId_ = bid;
        const auto nm = xml->getStringAttribute("name");
        if (nm.isNotEmpty())
            currentPatchName_ = nm;
    }
    currentPatchIdx_.store(std::clamp(xml->getIntAttribute("slot", 0), 0, 49), std::memory_order_release);
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
}

void OpenAMK3Processor::selectAbSlot(int slot) {
    abSlots_.selectSlot(slot,
                        [this]() { return capturePatchBlock(); },
                        [this](const juce::MemoryBlock& s) { applyPatchBlock(s); });
}

void OpenAMK3Processor::copyAbSlot() {
    abSlots_.copyActiveToOther([this]() { return capturePatchBlock(); });
}

void OpenAMK3Processor::undoEdit() {
    juce::MemoryBlock mb;
    if (undo_.undo(mb))
        applyPatchBlock(mb);
}

void OpenAMK3Processor::redoEdit() {
    juce::MemoryBlock mb;
    if (undo_.redo(mb))
        applyPatchBlock(mb);
}

void OpenAMK3Processor::pushUndoSnapshot(const juce::String& tag) {
    const auto blk = capturePatchBlock();
    undo_.pushSnapshot(blk, tag);
    abSlots_.captureCurrentIntoActive(blk);
}

void OpenAMK3Processor::syncMessageThreadState() {
    const int pc = pendingMidiProgram_.exchange(-1, std::memory_order_acq_rel);
    if (pc < 0 || pc >= k3::kTonesPerBank)
        return;
    const int msb = pendingMidiBankMsb_.load(std::memory_order_relaxed);
    const int lsb = pendingMidiBankLsb_.load(std::memory_order_relaxed);
    juce::String targetBank = currentBankId();
    if (msb >= 0 && lsb >= 0) {
        const auto mapped = patchManager_.resolveMidiBank(msb, lsb);
        if (mapped.isNotEmpty())
            targetBank = mapped;
    }
    selectBankPatch(targetBank, pc);
}

void OpenAMK3Processor::setShowcaseState(const k3::K3Patch& p,
                                         const k3::AdditiveHarmonics* optionalHarmonics,
                                         uint64_t heldLo,
                                         uint64_t heldHi,
                                         int bend14,
                                         int mod7,
                                         bool freezeScope)
{
    syncApvtsFromPatch(p);
    standalone_.reset();
    standalone_.setPatch(p);
    if (optionalHarmonics != nullptr)
        setAllAdditiveHarmonics(*optionalHarmonics, false);
    patchDirty_.store(false, std::memory_order_release);

    // Pre-render a vibrant 6-voice stereo chord trace into rtScopeRing_ (decimated 2x = ~2 full waveform cycles, zero clip)
    std::array<float, 2560> preL{}, preR{};
    standalone_.noteOn(60, 112);
    standalone_.noteOn(64, 108);
    standalone_.noteOn(67, 106);
    standalone_.noteOn(71, 102);
    standalone_.noteOn(74, 98);
    standalone_.noteOn(79, 96);
    standalone_.render(preL.data(), preR.data(), static_cast<int>(preL.size()));
    for (int i = 0; i < 256; ++i) {
        const size_t idx = static_cast<size_t>(2048 + i * 2);
        rtScopeRing_[static_cast<size_t>(i)] = 0.65f * (preL[idx] + preR[idx]);
    }
    rtScopeWritePos_ = 0;
    freezeScopeForShot_ = freezeScope;

    rtHeldLo_ = heldLo;
    rtHeldHi_ = heldHi;
    rtPitchBend14_ = std::clamp(bend14, 0, 16383);
    rtModWheel7_ = std::clamp(mod7, 0, 127);
    limiter_.process(preL.data() + 2304, preR.data() + 2304, 256);

    publishSnapshotRt(false);
}

suite::HardwareRomInfo OpenAMK3Processor::buildHardwareRomInfo(std::function<void()> onBrowse,
                                                               std::function<void()> onBackup,
                                                               std::function<void()> onRestore) const
{
    suite::HardwareRomInfo info;
    info.isHardwareEmulator = true;
    info.expectedFiles = "6P-16 (32KB OS), 6P-11 & 6P-12 (8KB PROMs), 6P-09 & 6P-10 (32KB Wave ROMs) or .zip";
    {
        std::lock_guard<std::mutex> lock(metaMutex_);
        info.loadedPath = savedRomPath_;
        info.firmwareRevision = romFirmwareStr_;
        info.crc32Hex = romCrcStr_;
        info.sha256 = romShaStr_;
        info.dspTelemetry = romLoaded_.load(std::memory_order_acquire)
            ? "4x 12.000 MHz 8031 (24 Voices) + 41.67 kHz Wave ASIC + 24x SSM2044 VCF + MN3009 BBD"
            : "Zero-ROM Clean-Room 24-Voice Harmonic Mipmap + 128-Harmonic DFT + 24x SSM2044 VCF + MN3009 BBD";
    }
    info.onBrowseRom = std::move(onBrowse);
    info.onBackupNvram = std::move(onBackup);
    info.onRestoreNvram = std::move(onRestore);
    return info;
}

juce::String OpenAMK3Processor::currentBankId() const {
    std::lock_guard<std::mutex> lock(bankMutex_);
    return currentBankId_;
}

juce::String OpenAMK3Processor::currentDisplayPatchName() const {
    std::lock_guard<std::mutex> lock(bankMutex_);
    return currentPatchName_;
}

int OpenAMK3Processor::getNumPrograms() {
    return k3::kTonesPerBank;
}

int OpenAMK3Processor::getCurrentProgram() {
    return std::clamp(currentPatchIdx_.load(std::memory_order_acquire), 0, k3::kTonesPerBank - 1);
}

void OpenAMK3Processor::setCurrentProgram(int index) {
    selectBankPatch(currentBankId(), std::clamp(index, 0, k3::kTonesPerBank - 1));
}

const juce::String OpenAMK3Processor::getProgramName(int index) {
    const int idx = std::clamp(index, 0, k3::kTonesPerBank - 1);
    std::lock_guard<std::mutex> lock(bankMutex_);
    if (const auto* b = findBank(currentBankId_))
        return b->names[static_cast<size_t>(idx)];
    return formatNumberedPatchName(idx, k3::alanMBankAPatchName(idx));
}

void OpenAMK3Processor::changeProgramName(int index, const juce::String& newName) {
    const int idx = std::clamp(index, 0, k3::kTonesPerBank - 1);
    std::lock_guard<std::mutex> lock(bankMutex_);
    if (auto* b = findBankMut(currentBankId_)) {
        if (!b->readOnly)
            b->names[static_cast<size_t>(idx)] = formatNumberedPatchName(idx, newName);
    }
    if (idx == currentPatchIdx_.load(std::memory_order_acquire))
        currentPatchName_ = formatNumberedPatchName(idx, newName);
}

void OpenAMK3Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::XmlElement root("OpenAMK3State");
    root.setAttribute("version", 1);
    root.setAttribute("bankId", currentBankId());
    root.setAttribute("patchIdx", currentPatchIdx_.load(std::memory_order_acquire));
    root.setAttribute("patchName", currentDisplayPatchName());
    root.setAttribute("patchDirty", patchDirty_.load(std::memory_order_acquire));
    root.setAttribute("activeParamNum", activeParamNum_.load(std::memory_order_acquire));
    root.setAttribute("additiveExpanded", additiveExpanded_.load(std::memory_order_acquire));
    root.setAttribute("keybedVisible", keybedVisible_.load(std::memory_order_acquire));

    {
        std::lock_guard<std::mutex> lock(metaMutex_);
        if (savedRomPath_.isNotEmpty())
            root.setAttribute("romPath", savedRomPath_);
    }

    const auto harms = currentAdditiveHarmonics();
    root.setAttribute("harmonicsHex", juce::String::toHexString(harms.data(), static_cast<int>(harms.size()), 0));

    auto stateCopy = apvts_.copyState();
    midiCc_.writeState(stateCopy);
    if (auto apvtsXml = stateCopy.createXml())
        root.addChildElement(apvtsXml.release());
    if (auto setXml = settings_.toXml())
        root.addChildElement(setXml.release());
    if (auto abXml = abSlots_.toXml())
        root.addChildElement(abXml.release());

    copyXmlToBinary(root, destData);
}

void OpenAMK3Processor::setStateInformation(const void* data, int sizeInBytes) {
    if (lastSession_ && lastSession_->shouldIgnoreIncomingState())
        return;

    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("OpenAMK3State"))
        return;

    std::unique_ptr<suite::LastSessionState::ScopedSuppression> suppressSession;
    if (lastSession_)
        suppressSession = std::make_unique<suite::LastSessionState::ScopedSuppression>(*lastSession_);

    const float prevMasterDb = settings_.rt.masterVolumeDb;
    const int prevLimMode = settings_.rt.limiterMode;
    const bool wasMasterLocked = settings_.rt.lockMasterSection;

    if (const auto* setXml = xml->getChildByName("OpenAMExtendedSettings")) {
        settings_.fromXml(setXml);
        if (wasMasterLocked) {
            settings_.rt.masterVolumeDb = prevMasterDb;
            settings_.rt.limiterMode = prevLimMode;
            settings_.rt.lockMasterSection = true;
        }
    }

    const auto savedRom = xml->getStringAttribute("romPath");
    if (savedRom.isNotEmpty() && !romLoaded_.load(std::memory_order_acquire)) {
        const juce::File rf(savedRom);
        if (rf.exists()) {
            juce::String msg;
            loadRomFileOrDir(rf, msg);
        }
    }

    const auto bankId = xml->getStringAttribute("bankId", kBankAlanMA);
    const int slot = std::clamp(xml->getIntAttribute("patchIdx", 0), 0, 49);
    selectBankPatch(bankId, slot);

    if (const auto* apvtsXml = xml->getChildByName(apvts_.state.getType())) {
        const auto tree = juce::ValueTree::fromXml(*apvtsXml);
        if (tree.isValid()) {
            suppressParamListener_.store(true, std::memory_order_release);
            apvts_.replaceState(tree);
            suite::resetMissingUnisonParams(apvts_, apvtsXml);
            for (auto* p : getParameters())
                if (auto* b = dynamic_cast<juce::AudioParameterBool*>(p))
                    p->setValue(b->get() ? 1.0f : 0.0f);
            suppressParamListener_.store(false, std::memory_order_release);
            midiCc_.restoreState(tree);
        }
    }

    juce::MemoryBlock harmBytes;
    harmBytes.loadFromHexString(xml->getStringAttribute("harmonicsHex"));
    if (harmBytes.getSize() == k3::kNumAdditiveHarmonics) {
        k3::AdditiveHarmonics harms{};
        std::memcpy(harms.data(), harmBytes.getData(), k3::kNumAdditiveHarmonics);
        setAllAdditiveHarmonics(harms, false);
    }

    const auto restoredPatch = buildPatchFromApvts();
    standalone_.setPatch(restoredPatch);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (boards_[0] && boards_[0]->hasRom()) {
            for (auto& b : boards_)
                b->applyPatchImmediate(restoredPatch, slot);
        }
    }

    {
        std::lock_guard<std::mutex> bLock(bankMutex_);
        const auto nm = xml->getStringAttribute("patchName");
        if (nm.isNotEmpty())
            currentPatchName_ = nm;
    }

    patchDirty_.store(xml->getBoolAttribute("patchDirty", false), std::memory_order_release);
    activeParamNum_.store(xml->getIntAttribute("activeParamNum", 10), std::memory_order_release);
    additiveExpanded_.store(xml->getBoolAttribute("additiveExpanded", false), std::memory_order_release);
    keybedVisible_.store(xml->getBoolAttribute("keybedVisible", settings_.keyboardVisible), std::memory_order_release);

    if (const auto* abXml = xml->getChildByName("OpenAMAbCompare"))
        abSlots_.fromXml(abXml);

    applyExtendedSettings(settings_);
    publishSnapshotRt(romLoaded_.load(std::memory_order_acquire));
    suppressSession.reset();
    if (lastSession_)
        lastSession_->onExternalStateRestored();
}

juce::AudioProcessorEditor* OpenAMK3Processor::createEditor() {
    return new OpenAMK3Editor(*this);
}

} // namespace k3_plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new k3_plugin::OpenAMK3Processor();
}
