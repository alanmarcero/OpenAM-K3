// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/K3StandaloneEngine.h"
#include "hw/K3Board.h"
#include "hw/K3Rom.h"
#include "plugin/K3Params.h"
#include "suite/AbSlots.h"
#include "suite/AnalogUnisonEnsemble.h"
#include "suite/AnalogUnisonStrip.h"
#include "suite/ExtendedSettings.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/MidiOutFramer.h"
#include "suite/ParameterUndo.h"
#include "suite/PatchBankManager.h"
#include "suite/PostFxRack.h"
#include "suite/SafetyLimiter.h"
#include "suite/StandaloneAudioBridge.h"
#include "sysex/K3Patch.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace k3_plugin {

struct ProcessorOptions {
    bool disableRomAutoDiscovery = false;
    bool disableLastSession = false;
    juce::File isolatedDataDir;
};

struct UiSnapshot {
    // 7-Segment LED Displays: Left = TONE (e.g. "I-01" or "A-11"), Right = PARAM / VALUE (e.g. "10  62")
    std::array<char, 5> leftLedChars{'I', '-', '0', '1', '\0'};
    std::array<char, 7> rightLedChars{'1', '0', ' ', ' ', '6', '2', '\0'};

    int activeSlot0to49 = 0;         // 0..49 -> Bank A..E (0..4), Tone 1..10 (0..9)
    int activeParamNum = 10;         // 1..39 (or 101=Porta, 102=Mono)
    int activeParamValue = 62;
    bool cartridgeMode = false;
    bool romLoaded = false;
    bool authenticDac = true;
    bool additiveExpanded = false;
    bool keybedVisible = true;
    bool midiActivity = false;

    std::array<float, 6> voiceLevels{};
    int activeVoices = 0;
    float peakL = 0.0f;
    float peakR = 0.0f;
    float limiterGrDb = 0.0f;
    bool limiterClipped = false;
    float panelVolume01 = 0.85f;

    std::array<float, 256> scope{};
    std::array<float, 128> osc1WavePreview{};
    std::array<float, 128> osc2WavePreview{};
    std::array<float, 128> additiveWavePreview{};
    k3::AdditiveHarmonics harmonics{};

    uint64_t heldNotesLo = 0u;
    uint64_t heldNotesHi = 0u;
    int pitchBend14 = 8192;
    int modWheel7 = 0;

    char patchName[32] = "01 Prism Brass";
    char bankName[32] = "Alan M Bank A";
    char romStatusText[48] = "STANDALONE DSP";
    k3::K3Patch patch = k3::makeInitPatch();
};

class OpenAMK3Processor final : public juce::AudioProcessor,
                                private juce::AudioProcessorValueTreeState::Listener {
public:
    static constexpr int kNumHwBoards = 4;
    static constexpr int kMaxTotalVoices = kNumHwBoards * k3::K3Board::kNumVoices;

    static ProcessorOptions& globalDefaultOptions() noexcept;

    OpenAMK3Processor();
    explicit OpenAMK3Processor(const ProcessorOptions& opts);
    ~OpenAMK3Processor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 12.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // UI -> Audio lock-free event pushers
    void sendUiSwitch(k3::K3Switch sw, bool pressed) noexcept;
    void stepUiAlphaDial(int deltaSteps) noexcept;
    void selectActiveParamCursor(int k3ParamNum);
    void stepActiveParamValue(int delta);
    void sendUiNoteOn(int midiNote, int velocity) noexcept;
    void sendUiNoteOff(int midiNote) noexcept;
    void sendUiPolyAftertouch(int midiNote, int pressure) noexcept;
    void sendUiChannelAftertouch(int pressure) noexcept;
    void sendUiPitchBend(int value14) noexcept;
    void sendUiModWheel(int value7) noexcept;
    void sendUiSustain(bool down) noexcept;
    void triggerPanic() noexcept;

    // User Additive Wave #32 live drawbar editing (128 harmonics, 0..31 each)
    void setAdditiveHarmonic(int harmonicIndex0to127, uint8_t level0to31, bool pushUndo = false);
    void setAllAdditiveHarmonics(const k3::AdditiveHarmonics& harmonics, bool pushUndo = true);
    void applyAdditivePreset(k3::AdditivePreset preset);
    k3::AdditiveHarmonics currentAdditiveHarmonics() const noexcept;

    // Non-RT patch / bank / SysEx / ROM management (message thread)
    bool loadRomFileOrDir(const juce::File& file, juce::String& outMessage);
    bool importSysexFile(const juce::File& file, juce::String& outMessage, bool toCartridge = false);
    bool exportCurrentPatchSysex(const juce::File& file) const;
    bool exportCurrentBankSysex(const juce::File& file) const;
    bool exportBankByIdSysex(const juce::String& bankId, const juce::File& file) const;
    bool exportAdditiveWaveSysex(const juce::File& file) const;
    bool exportUserBanksZip(const juce::File& zipFile) const;
    bool backupSram(const juce::File& file) const;
    bool restoreSram(const juce::File& file);

    void selectBankPatch(const juce::String& bankId, int slotIdx);
    void selectHardwareBankTone(int bankAtoE0to4, int tone0to9);
    void setCartridgeSelected(bool useCart);
    bool isCartridgeSelected() const noexcept { return cartridgeSelected_.load(std::memory_order_acquire); }
    void stepPatch(int delta);
    void loadInitPatch();
    void loadMutatedPatch(float amount01);
    void revertCurrentPatch();
    bool saveCurrentPatchToUserBank(const juce::String& patchName,
                                    const juce::String& category,
                                    bool createNewSlot,
                                    const juce::String& preferredBankId = {});
    void createUserBank(const juce::String& bankName);
    void renameUserBank(const juce::String& bankId, const juce::String& newName);
    void duplicateUserBank(const juce::String& bankId);
    void deleteUserBank(const juce::String& bankId);
    void renameUserPatch(const juce::String& bankId, int slotIndex, const juce::String& newName);
    void duplicateUserPatch(const juce::String& bankId, int slotIndex);
    void deleteUserPatch(const juce::String& bankId, int slotIndex);
    void copyPatchToClipboard();
    void pastePatchFromClipboard();
    void rescanUserBanks();

    // Drag-to-DAW rendered WAV preview (SUITE-040)
    juce::File renderPreviewWavFile();

    // View & Suite controls
    void setAdditiveExpanded(bool expanded) noexcept;
    bool isAdditiveExpanded() const noexcept { return additiveExpanded_.load(std::memory_order_acquire); }
    void setKeybedVisible(bool visible) noexcept;
    bool isKeybedVisible() const noexcept { return keybedVisible_.load(std::memory_order_acquire); }

    void applyExtendedSettings(const suite::ExtendedSettings& s);
    void saveDefaultSettings();
    bool loadScalaFile(const juce::File& file, juce::String& outError);
    bool loadKbmFile(const juce::File& file, juce::String& outError);
    bool loadTunFile(const juce::File& file, juce::String& outError);
    void resetTuningTo12Tet();
    void selectAbSlot(int slot);
    void copyAbSlot();
    int activeAbSlot() const noexcept { return abSlots_.activeSlot(); }
    void undoEdit();
    void redoEdit();
    bool canUndo() const noexcept { return undo_.canUndo(); }
    bool canRedo() const noexcept { return undo_.canRedo(); }
    void pushUndoSnapshot(const juce::String& tag = {});
    bool isPatchDirty() const noexcept { return patchDirty_.load(std::memory_order_acquire); }

    // Wait-free UI snapshot consumer
    const UiSnapshot& readUiSnapshot() noexcept { return snapshotBuf_.read(); }
    bool isRomLoaded() const noexcept { return romLoaded_.load(std::memory_order_acquire); }
    void syncMessageThreadState();
    void syncApvtsFromPatch(const k3::K3Patch& p);
    k3::K3Patch buildPatchFromApvts() const noexcept;
    void setShowcaseState(const k3::K3Patch& p,
                          const k3::AdditiveHarmonics* optionalHarmonics,
                          uint64_t heldLo,
                          uint64_t heldHi,
                          int bend14,
                          int mod7,
                          bool freezeScope);

    juce::AudioProcessorValueTreeState& apvts() noexcept { return apvts_; }
    MidiCcMapping& midiCc() noexcept { return midiCc_; }
    const suite::MtsEspClient& mtsClient() const noexcept { return mtsClient_; }
    suite::ExtendedSettings& extendedSettings() noexcept { return settings_; }
    suite::PatchBankManager& patchManager() noexcept { return patchManager_; }
    suite::HardwareRomInfo buildHardwareRomInfo(std::function<void()> onBrowse,
                                                std::function<void()> onBackup,
                                                std::function<void()> onRestore) const;

    juce::File dataDirectory() const;
    juce::File settingsFile() const;
    juce::String currentBankId() const;
    juce::String currentDisplayPatchName() const;
    int currentPatchIndex() const noexcept { return currentPatchIdx_.load(std::memory_order_acquire); }
    int activeParamCursor() const noexcept { return activeParamNum_.load(std::memory_order_acquire); }

private:
    struct UiCmd {
        enum class Type : uint8_t {
            Switch = 0,
            AlphaDial,
            NoteOn,
            NoteOff,
            PolyAt,
            ChanAt,
            PitchBend,
            ModWheel,
            Sustain,
            Panic,
            ApplyPatch,
            SetParam
        };
        Type type = Type::Panic;
        uint8_t a = 0u;
        uint8_t b = 0u;
        int16_t v16 = 0;
        k3::RawTone raw{};
    };

    struct StoredBank {
        juce::String id;
        juce::String name;
        suite::BankKind kind = suite::BankKind::Factory;
        bool readOnly = true;
        bool fromDiskScan = false;
        juce::File sourceFile;
        std::array<k3::RawTone, k3::kTonesPerBank> tones{};
        std::array<juce::String, k3::kTonesPerBank> names{};
        k3::AdditiveHarmonics harmonics = k3::makeDefaultAdditiveHarmonics();
        bool hasHarmonics = false;
    };

    void initAfterConstruction();
    juce::File userBanksRoot() const;
    void loadBundledBanks();
    void scanDiskUserBanks();
    void rebuildPatchManager();
    void runRomAutoDiscovery();
    bool commitRomSet(const k3::K3RomSet& set, const juce::String& sourcePath, juce::String& outMsg);

    void parameterChanged(const juce::String& paramID, float newValue) override;
    void drainUiCommandsRt(bool romReady, int maxPoly) noexcept;
    void processIncomingMidiRt(const juce::MidiBuffer& midi, bool romReady, const suite::RtSettings& rts, int maxPoly) noexcept;
    void sendHwNoteOnRt(int chSlot, uint8_t chBits, int note, int vel, int maxPoly) noexcept;
    void sendHwNoteOffRt(int chSlot, uint8_t chBits, int note) noexcept;
    void sendHwCtrlToAwakeRt(uint8_t status, uint8_t data1, uint8_t data2) noexcept;
    void clearHwRoutingRt(bool clearTails) noexcept;
    void updateHeldMaskRt(int note, bool down) noexcept;
    void publishSnapshotRt(bool romReady) noexcept;
    void formatLedDisplays(UiSnapshot& snap, const k3::K3Patch& p, int slot0to49, int paramNum) const noexcept;

    juce::MemoryBlock capturePatchBlock() const;
    void applyPatchBlock(const juce::MemoryBlock& mb);
    void pushRtSettings() noexcept;
    void rebuildCustomTuningTable();
    void clearActiveNoteMapRt() noexcept;
    void updateReportedLatency();
    const StoredBank* findBank(const juce::String& id) const noexcept;
    StoredBank* findBankMut(const juce::String& id) noexcept;

    ProcessorOptions opts_;
    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_;
    suite::MtsEspClient mtsClient_;
    suite::TuningTable tuningTable_;
    suite::ExtendedSettings settings_;
    suite::PatchBankManager patchManager_;
    suite::AbCompareSlots abSlots_;
    suite::StateUndoManager undo_;
    std::unique_ptr<suite::LastSessionState> lastSession_;

    mutable std::mutex boardMutex_;
    std::array<std::unique_ptr<k3::K3Board>, kNumHwBoards> boards_;
    k3::K3StandaloneEngine standalone_;
    suite::AnalogUnisonEnsemble analogUnison_;
    suite::AnalogUnisonParamRefs unisonRefs_;
    suite::PostFxRack postFx_;
    suite::SafetyLimiter limiter_;
    suite::MidiOutFramer<16384> midiOutFramer_;
    suite::SpscRing<UiCmd, 256> uiQueue_;
    suite::TripleBuffer<UiSnapshot> snapshotBuf_;
    suite::TripleBuffer<suite::RtSettings> rtSettingsBuf_;
    suite::TripleBuffer<std::array<double, 128>> rtTuningHzBuf_;
    std::atomic<bool> hasCustomTuning_{false};

    std::vector<k3_params::Spec> specs_;
    std::vector<std::atomic<float>*> rawParams_;
    std::atomic<float>* masterVolRaw_ = nullptr;
    std::atomic<float>* authenticDacRaw_ = nullptr;

    mutable std::mutex bankMutex_;
    std::vector<StoredBank> banks_;
    juce::String currentBankId_{"k3_alan_m_a"};
    juce::String lastInternalBankId_{"k3_alan_m_a"};
    juce::String lastCartridgeBankId_{"k3_alan_m_b"};
    juce::String currentPatchName_{"01 Prism Brass"};
    k3::RawTone cleanSlotRaw_{};
    k3::AdditiveHarmonics currentHarmonics_ = k3::makeDefaultAdditiveHarmonics();
    k3::K3Patch clipboardPatch_ = k3::makeInitPatch();
    k3::AdditiveHarmonics clipboardHarmonics_ = k3::makeDefaultAdditiveHarmonics();
    juce::String clipboardPatchName_;
    bool hasClipboardPatch_ = false;

    std::atomic<int> currentPatchIdx_{0};
    std::atomic<int> activeParamNum_{10};
    std::atomic<bool> cartridgeSelected_{false};
    std::atomic<bool> romLoaded_{false};
    std::atomic<bool> additiveExpanded_{false};
    std::atomic<bool> keybedVisible_{true};
    std::atomic<bool> suppressParamListener_{false};
    std::atomic<bool> patchDirty_{false};
    std::atomic<int> pendingMidiBankMsb_{-1};
    std::atomic<int> pendingMidiBankLsb_{-1};
    std::atomic<int> pendingMidiProgram_{-1};

    mutable std::mutex metaMutex_;
    juce::String savedRomPath_;
    juce::String romFirmwareStr_{"STANDALONE DSP"};
    juce::String romCrcStr_{"-"};
    juce::String romShaStr_{"-"};
    juce::String romWarningStr_;

    struct HwBoardCtrlState {
        int pitchBend14 = 8192;
        int modWheel7 = 0;
        int chanPressure7 = 0;
        int volumeCc7 = 127;
        bool sustainDown = false;
    };

    // Audio-thread state
    double sampleRate_ = 48000.0;
    uint64_t rtHeldLo_ = 0u;
    uint64_t rtHeldHi_ = 0u;
    std::array<std::array<int8_t, 128>, 16> rtActiveNoteMap_{};
    std::array<std::array<int8_t, 128>, 17> rtHwNoteBoard_{};
    std::array<int, kNumHwBoards> rtHwBoardHeld_{};
    std::array<uint64_t, kNumHwBoards> rtHwBoardSusLo_{};
    std::array<uint64_t, kNumHwBoards> rtHwBoardSusHi_{};
    std::array<int, kNumHwBoards> rtHwBoardTailSamples_{};
    std::array<HwBoardCtrlState, kNumHwBoards> rtHwBoardCtrl_{};
    int rtHwNextBoardCursor_ = 0;
    int rtChanPressure7_ = 0;
    int rtVolumeCc7_ = 127;
    bool rtHwSustainDown_ = false;
    std::array<double, 128> rtMtsHz_{};
    int rtPitchBend14_ = 8192;
    int rtModWheel7_ = 0;
    int rtBankMsb_ = 0;
    int rtBankLsb_ = 0;
    int rtMidiActivityHold_ = 0;
    float rtPanelVolSmooth_ = 0.85f;
    bool bypassReleased_ = false;
    bool freezeScopeForShot_ = false;
    int rtScopeDecim_ = 0;
    std::array<float, 256> rtScopeRing_{};
    int rtScopeWritePos_ = 0;
    int rtLastFwTone_ = 1;
    std::uint32_t rtLastCcRev_ = 0u;
    juce::MidiBuffer rtDeferredMidi_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAMK3Processor)
};

} // namespace k3_plugin
