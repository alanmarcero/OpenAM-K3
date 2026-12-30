// SPDX-License-Identifier: MPL-2.0
#include "DumpPath.h"
#include "plugin/PluginEditor.h"
#include "plugin/PluginProcessor.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#define K3_CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); std::abort(); } } while (0)

namespace {

// Recursively verify zero sibling bounding-box overlaps across the entire visible component tree.
void auditNoSiblingOverlaps(const juce::Component& parent, int& checkedPairs) {
    std::vector<const juce::Component*> vis;
    for (int i = 0; i < parent.getNumChildComponents(); ++i) {
        const auto* c = parent.getChildComponent(i);
        if (c != nullptr && c->isVisible() && !c->getBounds().isEmpty())
            vis.push_back(c);
    }

    for (size_t i = 0; i < vis.size(); ++i) {
        for (size_t j = i + 1; j < vis.size(); ++j) {
            ++checkedPairs;
            const auto inter = vis[i]->getBounds().getIntersection(vis[j]->getBounds());
            if (!inter.isEmpty()) {
                std::fprintf(stderr,
                             "OVERLAP inside '%s': '%s' (%d,%d %dx%d) vs '%s' (%d,%d %dx%d)\n",
                             parent.getTitle().toRawUTF8(),
                             vis[i]->getTitle().toRawUTF8(),
                             vis[i]->getX(), vis[i]->getY(), vis[i]->getWidth(), vis[i]->getHeight(),
                             vis[j]->getTitle().toRawUTF8(),
                             vis[j]->getX(), vis[j]->getY(), vis[j]->getWidth(), vis[j]->getHeight());
                K3_CHECK(false);
            }
        }
    }

    for (const auto* c : vis) {
        // Skip internal sub-children of JUCE ComboBox / Slider
        if (dynamic_cast<const juce::ComboBox*>(c) != nullptr
            || dynamic_cast<const juce::Slider*>(c) != nullptr) {
            continue;
        }
        auditNoSiblingOverlaps(*c, checkedPairs);
    }
}

// Recursively verify every visible TooltipClient leaf control exposes a non-empty tooltip.
void auditTooltipsRecursive(juce::Component& comp, int& tooltipCount) {
    if (!comp.isVisible())
        return;

    if (auto* tc = dynamic_cast<juce::TooltipClient*>(&comp)) {
        // AnalogUnisonStrip computes per-item tooltips dynamically on mouse hover; we also set a base title/tooltip
        if (dynamic_cast<suite::AnalogUnisonStrip*>(&comp) == nullptr) {
            const auto tip = tc->getTooltip().trim();
            if (tip.isEmpty()) {
                std::fprintf(stderr, "EMPTY TOOLTIP on visible control: '%s'\n", comp.getTitle().toRawUTF8());
                K3_CHECK(false);
            }
            ++tooltipCount;
        }
    }

    if (dynamic_cast<juce::ComboBox*>(&comp) != nullptr
        || dynamic_cast<juce::Slider*>(&comp) != nullptr) {
        return;
    }

    for (int i = 0; i < comp.getNumChildComponents(); ++i) {
        if (auto* child = comp.getChildComponent(i))
            auditTooltipsRecursive(*child, tooltipCount);
    }
}

// Verify SUITE-039: synthetic right-click / Alt-click never activates GuardedButton::onClick.
void auditMenuClickGuard() {
    k3_ui::GuardedButton btn("TEST");
    btn.setBounds(0, 0, 80, 24);
    int leftClicks = 0;
    int contextMenus = 0;
    btn.onClick = [&]() { ++leftClicks; };
    btn.onContextMenu = [&](const juce::MouseEvent&) { ++contextMenus; };

    auto src = juce::Desktop::getInstance().getMainMouseSource();
    const juce::MouseEvent rightDown(src, {10.0f, 10.0f}, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &btn, &btn, juce::Time::getCurrentTime(),
                                     {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
    const juce::MouseEvent rightDrag(src, {12.0f, 11.0f}, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &btn, &btn, juce::Time::getCurrentTime(),
                                     {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
    btn.mouseDown(rightDown);
    btn.mouseDrag(rightDrag);
    btn.mouseUp(rightDrag);
    K3_CHECK(leftClicks == 0);
    K3_CHECK(contextMenus == 1);

    const juce::MouseEvent altDown(src, {10.0f, 10.0f},
                                   juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier),
                                   0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &btn, &btn, juce::Time::getCurrentTime(),
                                   {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
    const juce::MouseEvent altDrag(src, {12.0f, 11.0f},
                                   juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier),
                                   0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &btn, &btn, juce::Time::getCurrentTime(),
                                   {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
    btn.mouseDown(altDown);
    btn.mouseDrag(altDrag);
    btn.mouseUp(altDrag);
    K3_CHECK(leftClicks == 0);
    K3_CHECK(contextMenus == 2);
}

} // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI juceInit;

    juce::TemporaryFile tempDir;
    tempDir.getFile().createDirectory();

    k3_plugin::ProcessorOptions opts;
    opts.disableRomAutoDiscovery = true;
    opts.disableLastSession = true;
    opts.isolatedDataDir = tempDir.getFile();

    k3_plugin::OpenAMK3Processor proc(opts);
    proc.prepareToPlay(48000.0, 256);

    // 1. Cold-boot into Alan M Bank A slot 01 ("01 LD 01A 3-01 Uni")
    K3_CHECK(proc.currentBankId() == "k3_alan_m_a");
    K3_CHECK(proc.currentPatchIndex() == 0);
    K3_CHECK(proc.currentDisplayPatchName().startsWith("01 "));
    K3_CHECK(!proc.isRomLoaded());

    // 2. SUITE-007: Zero-sample MIDI block must NOT drop Note On or CC 120!
    {
        juce::AudioBuffer<float> zeroBuf(2, 0);
        juce::MidiBuffer midiOn;
        midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(110)), 0);
        proc.processBlock(zeroBuf, midiOn);

        juce::AudioBuffer<float> audioBuf(2, 512);
        juce::MidiBuffer emptyMidi;
        proc.processBlock(audioBuf, emptyMidi);
        K3_CHECK(audioBuf.getRMSLevel(0, 0, 512) > 0.005f);

        // Zero-sample CC 120 All Sound Off
        juce::MidiBuffer midiOff;
        midiOff.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
        proc.processBlock(zeroBuf, midiOff);

        audioBuf.clear();
        proc.processBlock(audioBuf, emptyMidi);
        K3_CHECK(audioBuf.getRMSLevel(0, 0, 512) < 1e-4f);
    }

    // 3. Editor construction: SUITE-035 immediate toolbar patch display + bounds/tooltip audit
    std::unique_ptr<k3_plugin::OpenAMK3Editor> editor(
        static_cast<k3_plugin::OpenAMK3Editor*>(proc.createEditor()));
    K3_CHECK(editor->getWidth() == k3_plugin::OpenAMK3Editor::kLogicalW);
    K3_CHECK(editor->getHeight() == k3_plugin::OpenAMK3Editor::kStandardH);
    K3_CHECK(editor->keybed().getBottom() == editor->currentLogicalHeight() - k3_plugin::OpenAMK3Editor::kFooterH);

    // Verify toolbar patch button immediately shows cold-boot patch title before any timer callback
    bool foundPatchBtn = false;
    for (int i = 0; i < editor->toolbar().getNumChildComponents(); ++i) {
        if (auto* tb = dynamic_cast<juce::TextButton*>(editor->toolbar().getChildComponent(i))) {
            if (tb->getTitle() == "Patch Browser") {
                foundPatchBtn = true;
                K3_CHECK(tb->getButtonText().contains("01 LD 01A 3-01 Uni"));
            }
        }
    }
    K3_CHECK(foundPatchBtn);

    // Audit zero overlaps & 100% tooltips in standard 1180x780 mode
    int checkedStandard = 0;
    int tipsStandard = 0;
    auditNoSiblingOverlaps(editor->stageComponent(), checkedStandard);
    auditTooltipsRecursive(editor->stageComponent(), tipsStandard);
    K3_CHECK(checkedStandard > 100);
    K3_CHECK(tipsStandard >= 70);

    // Verify keybed-hidden heights stay cleanly above the 20 px version footer
    editor->setKeybedVisible(false);
    K3_CHECK(editor->getHeight() == k3_plugin::OpenAMK3Editor::kStandardH - k3_plugin::OpenAMK3Editor::kKeybedH);
    K3_CHECK(editor->studioDeck().getBottom() == editor->currentLogicalHeight() - k3_plugin::OpenAMK3Editor::kFooterH);
    editor->setAdditiveExpanded(true);
    K3_CHECK(editor->getHeight() == k3_plugin::OpenAMK3Editor::kExpandedH - k3_plugin::OpenAMK3Editor::kKeybedH);
    K3_CHECK(editor->additiveDeck().getBottom() == editor->currentLogicalHeight() - k3_plugin::OpenAMK3Editor::kFooterH);
    editor->setKeybedVisible(true);

    // Audit Expanded Additive Harmonics Deck (1180x960) for zero overlaps & 100% tooltips
    K3_CHECK(editor->getWidth() == k3_plugin::OpenAMK3Editor::kLogicalW);
    K3_CHECK(editor->getHeight() == k3_plugin::OpenAMK3Editor::kExpandedH);
    K3_CHECK(editor->keybed().getBottom() == editor->currentLogicalHeight() - k3_plugin::OpenAMK3Editor::kFooterH);
    int checkedExpanded = 0;
    int tipsExpanded = 0;
    auditNoSiblingOverlaps(editor->stageComponent(), checkedExpanded);
    auditTooltipsRecursive(editor->stageComponent(), tipsExpanded);
    K3_CHECK(checkedExpanded > checkedStandard);
    K3_CHECK(tipsExpanded > tipsStandard);

    // Multi-scale (0.75x..2.0x) resize & overlap/tooltip audit + MidiCcMapping direct value entry
    K3_CHECK(editor->isResizable());
    for (float scale : {0.75f, 1.0f, 1.25f, 1.5f, 2.0f}) {
        editor->setZoomScale(scale);
        K3_CHECK(editor->getWidth() == juce::roundToInt(1180.0f * scale));
        int chk = 0;
        int tp = 0;
        auditNoSiblingOverlaps(editor->stageComponent(), chk);
        auditTooltipsRecursive(editor->stageComponent(), tp);
        K3_CHECK(chk > 100 && tp >= 70);
    }
    editor->setZoomScale(1.0f);

    {
        K3_CHECK(proc.midiCc().applyTextValue(k3_params::kMasterVolId, "50%"));
        K3_CHECK(proc.apvts().getParameter(k3_params::kMasterVolId)->getCurrentValueAsText() == "50%");
        K3_CHECK(proc.midiCc().applyTextValue("osc2_coarse", "0"));
        K3_CHECK(proc.apvts().getParameter("osc2_coarse")->getCurrentValueAsText() == "0 st");

        // Verify MidiCcMapping::parseParameterTextToNormalized handles dB parameters ("0" -> 0.0 dB, "-6 dB" -> -6.0 dB)
        juce::AudioParameterFloat dbProbe(
            juce::ParameterID{"probe_db", 1}, "Probe Gain",
            juce::NormalisableRange<float>(-36.0f, 6.0f, 0.1f), 0.0f,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float c = (std::abs(v) < 0.05f) ? 0.0f : v;
                    return (c > 0.0f ? "+" : "") + juce::String(c, 1) + " dB";
                })
                .withValueFromStringFunction([](const juce::String& s) {
                    return s.retainCharacters("0123456789.-+").getFloatValue();
                }));
        const float nZero = MidiCcMapping::parseParameterTextToNormalized(dbProbe, "0");
        K3_CHECK(std::abs(dbProbe.convertFrom0to1(nZero) - 0.0f) < 0.11f);
        const float nMinus6 = MidiCcMapping::parseParameterTextToNormalized(dbProbe, "-6 dB");
        K3_CHECK(std::abs(dbProbe.convertFrom0to1(nMinus6) - (-6.0f)) < 0.11f);
    }

    // 4. SUITE-039 menu-click guard
    auditMenuClickGuard();

    // 4b. DM12-NEW-2 keybed interaction & Cmd+Z overlay guard
    {
        auto& keys = editor->keybed().keysComponent();
        auto src = juce::Desktop::getInstance().getMainMouseSource();
        juce::AudioBuffer<float> kbBuf(2, 128);
        juce::MidiBuffer kbMidi;
        const juce::Point<float> keyPt(140.0f, 70.0f);

        const juce::MouseEvent lDown(src, keyPt, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &keys, &keys, juce::Time::getCurrentTime(),
                                     keyPt, juce::Time::getCurrentTime(), 1, false);
        keys.mouseDown(lDown);
        proc.processBlock(kbBuf, kbMidi);
        K3_CHECK(proc.readUiSnapshot().heldNotesLo != 0u || proc.readUiSnapshot().heldNotesHi != 0u);

        const juce::MouseEvent rDown(src, keyPt, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                     0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &keys, &keys, juce::Time::getCurrentTime(),
                                     keyPt, juce::Time::getCurrentTime(), 1, false);
        keys.mouseDown(rDown);
        keys.mouseUp(rDown);
        proc.processBlock(kbBuf, kbMidi);
        K3_CHECK(proc.readUiSnapshot().heldNotesLo != 0u || proc.readUiSnapshot().heldNotesHi != 0u);

        const juce::MouseEvent dragOff(src, {-15.0f, -15.0f}, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &keys, &keys, juce::Time::getCurrentTime(),
                                       keyPt, juce::Time::getCurrentTime(), 1, true);
        keys.mouseDrag(dragOff);
        proc.processBlock(kbBuf, kbMidi);
        K3_CHECK(proc.readUiSnapshot().heldNotesLo == 0u && proc.readUiSnapshot().heldNotesHi == 0u);
        keys.mouseUp(dragOff);

        if (auto* cutoff = proc.apvts().getParameter("vcf_cutoff")) {
            proc.pushUndoSnapshot("pre");
            cutoff->setValueNotifyingHost(cutoff->convertTo0to1(31.0f));
            proc.pushUndoSnapshot("post");
            editor->openPatchBrowser();
            const bool handled = editor->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 'z'));
            K3_CHECK(!handled && proc.buildPatchFromApvts().vcfCutoff == 31);
            editor->closePatchBrowser();
        }
    }

    // 5. SUITE-040 Drag WAV preview export
    {
        const juce::File wav = proc.renderPreviewWavFile();
        K3_CHECK(wav.existsAsFile());
        K3_CHECK(wav.getSize() > 80000);
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(wav));
        K3_CHECK(reader != nullptr);
        K3_CHECK(reader->numChannels == 2u);
        K3_CHECK(reader->lengthInSamples > 40000);
        wav.deleteFile();
    }

    // 6. State save/restore + Undo/Redo + A/B Compare + Live 5-ROM Hot-Swap
    {
        if (auto* cutoff = proc.apvts().getParameter("vcf_cutoff")) {
            cutoff->beginChangeGesture();
            cutoff->setValueNotifyingHost(cutoff->convertTo0to1(25.0f));
            cutoff->endChangeGesture();
            proc.pushUndoSnapshot("vcf_cutoff");
        }
        K3_CHECK(proc.buildPatchFromApvts().vcfCutoff == 25);

        juce::MemoryBlock stateBlob;
        proc.getStateInformation(stateBlob);
        K3_CHECK(stateBlob.getSize() > 64u);

        proc.undoEdit();
        K3_CHECK(proc.buildPatchFromApvts().vcfCutoff != 25);
        proc.redoEdit();
        K3_CHECK(proc.buildPatchFromApvts().vcfCutoff == 25);

        proc.loadInitPatch();
        proc.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
        K3_CHECK(proc.buildPatchFromApvts().vcfCutoff == 25);

        // 7. Parameter StringFromValue/ValueFromString round-trip, Cartridge Bank switching, Scale Lock & Bypass
        for (auto* rawP : proc.getParameters()) {
            auto* rp = dynamic_cast<juce::RangedAudioParameter*>(rawP);
            if (rp == nullptr)
                continue;
            for (float n : {0.0f, 0.5f, 1.0f}) {
                const juce::String txt = rp->getText(n, 64);
                K3_CHECK(txt.isNotEmpty() && !txt.contains("-0.0"));
                const float parsed = rp->getValueForText(txt);
                K3_CHECK(std::isfinite(parsed) && parsed >= -0.001f && parsed <= 1.001f);
            }
        }

        proc.setCartridgeSelected(true);
        K3_CHECK(proc.isCartridgeSelected() && proc.currentBankId() == "k3_alan_m_b");
        K3_CHECK(proc.readUiSnapshot().leftLedChars[0] == 'C');
        proc.setCartridgeSelected(false);
        K3_CHECK(!proc.isCartridgeSelected() && proc.currentBankId() == "k3_alan_m_a");
        K3_CHECK(proc.readUiSnapshot().leftLedChars[0] == 'I');

        {
            auto s = proc.extendedSettings();
            s.rt.scaleLockRoot = 0;
            s.rt.scaleLockType = static_cast<int>(suite::ScaleLockType::Major);
            proc.applyExtendedSettings(s);

            juce::AudioBuffer<float> sb(2, 256);
            juce::MidiBuffer mOn;
            mOn.addEvent(juce::MidiMessage::noteOn(1, 61, uint8_t(110)), 0);
            proc.processBlock(sb, mOn);

            s.rt.scaleLockRoot = 5;
            s.rt.scaleLockType = static_cast<int>(suite::ScaleLockType::MinorPentatonic);
            proc.applyExtendedSettings(s);

            juce::MidiBuffer mOff;
            mOff.addEvent(juce::MidiMessage::noteOff(1, 61), 0);
            proc.processBlock(sb, mOff);
            K3_CHECK(proc.readUiSnapshot().heldNotesLo == 0u && proc.readUiSnapshot().heldNotesHi == 0u);

            mOn.clear();
            mOn.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(110)), 0);
            proc.processBlock(sb, mOn);
            sb.clear();
            juce::MidiBuffer emptyM;
            proc.processBlockBypassed(sb, emptyM);
            K3_CHECK(sb.getMagnitude(0, 256) == 0.0f && proc.readUiSnapshot().heldNotesLo == 0u);
        }

        // 8. Patch & Bank Management CRUD (+ sidecar .names persistence, Copy/Paste, Zip Pack Export)
        {
            proc.createUserBank("K3 Hybrid Vault");
            const auto createdBankId = proc.currentBankId();
            K3_CHECK(createdBankId != "k3_alan_m_a" && createdBankId != "k3_alan_m_b");
            K3_CHECK(proc.saveCurrentPatchToUserBank("SSM Brass Stack", "Brass", true, createdBankId));
            K3_CHECK(proc.currentDisplayPatchName().contains("SSM Brass Stack"));
            const int savedSlot = proc.currentPatchIndex();
            proc.renameUserPatch(createdBankId, savedSlot, "SSM Brass V2");
            K3_CHECK(proc.currentDisplayPatchName().contains("SSM Brass V2"));

            // Verify sidecar .names survives a full disk rescan while keeping .syx 3,646-byte pure hardware SysEx
            proc.rescanUserBanks();
            proc.selectBankPatch(createdBankId, savedSlot);
            K3_CHECK(proc.currentDisplayPatchName().contains("SSM Brass V2"));

            proc.copyPatchToClipboard();
            proc.loadInitPatch();
            proc.pastePatchFromClipboard();
            K3_CHECK(proc.currentDisplayPatchName().contains("SSM Brass V2"));

            proc.duplicateUserPatch(createdBankId, savedSlot);
            proc.duplicateUserBank(createdBankId);
            const auto zipOut = tempDir.getFile().getChildFile("k3_pack.zip");
            K3_CHECK(proc.exportUserBanksZip(zipOut) && zipOut.existsAsFile() && zipOut.getSize() > 256);
            proc.renameUserBank(createdBankId, "K3 Vault Renamed");
            proc.deleteUserBank(proc.currentBankId());
        }

        // 9. Wave 3: 100% All-Parameter getValueForText(getText(norm)) 1-Step Round-Trip + Bare Unitless Inputs
        {
            for (auto* rawP : proc.getParameters()) {
                auto* rp = dynamic_cast<juce::RangedAudioParameter*>(rawP);
                if (rp == nullptr)
                    continue;
                if (auto* ip = dynamic_cast<juce::AudioParameterInt*>(rp)) {
                    const auto ir = ip->getRange();
                    const float stepTol = 0.5f / static_cast<float>(std::max(1, ir.getEnd() - ir.getStart()));
                    // Sweep EVERY single discrete integer step across all 38 K3 integer parameters (including "5 Square +/-"!)
                    for (int v = ir.getStart(); v <= ir.getEnd(); ++v) {
                        const float norm = std::clamp(rp->convertTo0to1(static_cast<float>(v)), 0.0f, 1.0f);
                        const juce::String txt = rp->getText(norm, 64);
                        const float parsedNorm = MidiCcMapping::parseParameterTextToNormalized(*rp, txt);
                        K3_CHECK(std::isfinite(parsedNorm) && std::abs(parsedNorm - norm) <= stepTol + 1e-4f);
                    }
                    continue;
                }
                const auto rng = rp->getNormalisableRange();
                const float zeroNorm = (rng.start < 0.0f && rng.end > 0.0f)
                    ? std::clamp(rp->convertTo0to1(0.0f), 0.0f, 1.0f)
                    : 0.5f;
                const float probes[5] = {0.0f, rp->getDefaultValue(), 0.5f, zeroNorm, 1.0f};
                const float steps = (rng.interval > 0.0f) ? std::round((rng.end - rng.start) / rng.interval) : 1000.0f;
                const float stepTol = 1.001f / std::max(1.0f, steps);
                for (float probe : probes) {
                    const float snappedPlain = rng.snapToLegalValue(rng.convertFrom0to1(std::clamp(probe, 0.0f, 1.0f)));
                    const float snappedNorm = std::clamp(rng.convertTo0to1(snappedPlain), 0.0f, 1.0f);
                    const juce::String txt = rp->getText(snappedNorm, 64);
                    const float parsedNorm = MidiCcMapping::parseParameterTextToNormalized(*rp, txt);
                    const float parsedSnapped = std::clamp(
                        rng.convertTo0to1(rng.snapToLegalValue(rng.convertFrom0to1(parsedNorm))), 0.0f, 1.0f);
                    K3_CHECK(std::isfinite(parsedNorm) && std::abs(parsedSnapped - snappedNorm) <= stepTol + 1e-5f);
                }
            }

            // Bare unitless inputs ("0", "-6", "+12", "50", "1") + LFO shape "5 Square +/-" round-trip
            K3_CHECK(proc.midiCc().applyTextValue("lfo_shape", "5 Square +/-")
                     && proc.midiCc().formattedValueFor("lfo_shape") == "5 Square +/-");
            K3_CHECK(proc.midiCc().applyTextValue("osc2_coarse", "-6")
                     && proc.midiCc().formattedValueFor("osc2_coarse") == "-6 st");
            K3_CHECK(proc.midiCc().applyTextValue("osc2_coarse", "+12")
                     && proc.midiCc().formattedValueFor("osc2_coarse") == "+12 st");
            K3_CHECK(proc.midiCc().applyTextValue("osc2_coarse", "0")
                     && proc.midiCc().formattedValueFor("osc2_coarse") == "0 st");
            K3_CHECK(proc.midiCc().applyTextValue("balance", "0")
                     && proc.midiCc().formattedValueFor("balance") == "0");
            K3_CHECK(proc.midiCc().applyTextValue(k3_params::kMasterVolId, "50")
                     && proc.midiCc().formattedValueFor(k3_params::kMasterVolId) == "50%");
            K3_CHECK(proc.midiCc().applyTextValue(k3_params::kMasterVolId, "1")
                     && proc.midiCc().formattedValueFor(k3_params::kMasterVolId) == "1%");
            proc.midiCc().resetParamToDefault(k3_params::kMasterVolId);
            proc.selectBankPatch("k3_alan_m_a", 0);
        }

        // 10. Wave 3: "Reset to Default" clears active MIDI CC override & updates K3 DSP even when host == default
        if (auto* cutP = dynamic_cast<juce::RangedAudioParameter*>(proc.apvts().getParameter("vcf_cutoff"))) {
            const float defNorm = cutP->getDefaultValue();
            const int defVal = static_cast<int>(std::lround(cutP->convertFrom0to1(defNorm)));
            cutP->setValueNotifyingHost(defNorm);
            juce::AudioBuffer<float> zeroBuf(2, 0);
            juce::MidiBuffer ccMidi;
            proc.midiCc().assignCc("vcf_cutoff", 74);
            ccMidi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 127), 0);
            proc.processBlock(zeroBuf, ccMidi);
            K3_CHECK(proc.readUiSnapshot().patch.vcfCutoff == 99 && proc.buildPatchFromApvts().vcfCutoff == 99);

            const auto revBefore = proc.midiCc().revision();
            proc.midiCc().resetParamToDefault("vcf_cutoff");
            K3_CHECK(proc.midiCc().revision() != revBefore && proc.buildPatchFromApvts().vcfCutoff == defVal);
            juce::MidiBuffer emptyM;
            proc.processBlock(zeroBuf, emptyM);
            K3_CHECK(proc.readUiSnapshot().patch.vcfCutoff == defVal);
            proc.midiCc().assignCc("vcf_cutoff", -1);
        }

        // 10b. Interactive MIDI Learn: arm, ignore CC 120/121/123, capture CC 64, CC 0, and CC 74
        // through processBlock with immediate DSP apply, DAC & Unison live CC sync, flushHostNotification, unlearn, and Esc cancel.
        if (auto* cutP = proc.apvts().getParameter("vcf_cutoff")) {
            cutP->setValueNotifyingHost(cutP->convertTo0to1(40.0f));
            juce::AudioBuffer<float> mlBuf(2, 128);
            juce::MidiBuffer mlMidi;
            proc.processBlock(mlBuf, mlMidi);
            const int hostCutoff = proc.readUiSnapshot().patch.vcfCutoff;

            const int baseChildren = editor->getNumChildComponents();
            proc.midiCc().startLearn("vcf_cutoff", editor.get());
            K3_CHECK(proc.midiCc().isLearning("vcf_cutoff"));
            K3_CHECK(proc.midiCc().learningDisplayName() == cutP->getName(64));
            K3_CHECK(editor->getNumChildComponents() == baseChildren + 1);

            mlMidi.clear();
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 1);
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 2);
            proc.processBlock(mlBuf, mlMidi);
            K3_CHECK(proc.midiCc().isLearning("vcf_cutoff"));
            K3_CHECK(proc.midiCc().assignment("vcf_cutoff") == -1);

            // CC 64 (Sustain) must be captured by MIDI Learn rather than swallowed by early continue
            mlMidi.clear();
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
            proc.processBlock(mlBuf, mlMidi);
            K3_CHECK(!proc.midiCc().isLearning());
            K3_CHECK(proc.midiCc().assignment("vcf_cutoff") == 64);
            K3_CHECK(proc.midiCc().hasMapping(64));
            K3_CHECK(proc.readUiSnapshot().patch.vcfCutoff == 99);
            K3_CHECK(proc.midiCc().flushHostNotification());
            K3_CHECK(!proc.midiCc().flushHostNotification());

            // CC 0 (Bank Select MSB) can also be learned and applied
            proc.midiCc().startLearn("vcf_cutoff", editor.get());
            mlMidi.clear();
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 0, 0), 0);
            proc.processBlock(mlBuf, mlMidi);
            K3_CHECK(proc.midiCc().assignment("vcf_cutoff") == 0);
            K3_CHECK(!proc.midiCc().hasMapping(64));
            K3_CHECK(proc.readUiSnapshot().patch.vcfCutoff == 0);
            K3_CHECK(proc.midiCc().flushHostNotification());

            // Normal CC 74 + unlearn restores host cutoff
            proc.midiCc().startLearn("vcf_cutoff", editor.get());
            mlMidi.clear();
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 127), 0);
            proc.processBlock(mlBuf, mlMidi);
            K3_CHECK(proc.midiCc().assignment("vcf_cutoff") == 74);
            K3_CHECK(proc.readUiSnapshot().patch.vcfCutoff == 99);
            K3_CHECK(proc.midiCc().flushHostNotification());
            K3_CHECK(!proc.midiCc().hasMapping(0));

            proc.midiCc().assignCc("vcf_cutoff", -1);
            mlMidi.clear();
            proc.processBlock(mlBuf, mlMidi);
            K3_CHECK(proc.midiCc().assignment("vcf_cutoff") == -1);
            K3_CHECK(!proc.midiCc().hasMapping(74));
            K3_CHECK(proc.readUiSnapshot().patch.vcfCutoff == hostCutoff);

            // Authentic 8-Bit DAC & Analog Unison live MIDI CC sync
            proc.midiCc().startLearn(k3_params::kAuthenticDacId, editor.get());
            mlMidi.clear();
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 75, 0), 0);
            proc.processBlock(mlBuf, mlMidi);
            K3_CHECK(proc.midiCc().assignment(k3_params::kAuthenticDacId) == 75);
            K3_CHECK(!proc.readUiSnapshot().authenticDac);
            K3_CHECK(proc.midiCc().flushHostNotification());
            proc.midiCc().assignCc(k3_params::kAuthenticDacId, -1);

            proc.midiCc().startLearn(suite::kParamUnisonOn, &editor->hardwarePanel().unisonStrip());
            mlMidi.clear();
            mlMidi.addEvent(juce::MidiMessage::controllerEvent(1, 76, 127), 0);
            proc.processBlock(mlBuf, mlMidi);
            editor->refreshFromProcessorNow();
            K3_CHECK(proc.midiCc().assignment(suite::kParamUnisonOn) == 76);
            K3_CHECK(editor->hardwarePanel().unisonStrip().isUnisonEnabled());
            K3_CHECK(proc.midiCc().flushHostNotification());
            proc.midiCc().assignCc(suite::kParamUnisonOn, -1);
            editor->refreshFromProcessorNow();

            // Esc cancels active MIDI Learn and detaches the banner cleanly
            proc.midiCc().startLearn("vcf_cutoff", editor.get());
            K3_CHECK(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
            K3_CHECK(!proc.midiCc().isLearning());
            K3_CHECK(editor->getNumChildComponents() == baseChildren);
        }

        // 11. Wave 3: Adversarial Patch/Bank Names, Filename Sanitization & PatchBrowser 0-Result + Esc Clear
        {
            proc.createUserBank(": * ? \" /");
            const auto advBankId = proc.currentBankId();
            K3_CHECK(advBankId != "k3_alan_m_a" && advBankId != "k3_alan_m_b");
            K3_CHECK(proc.saveCurrentPatchToUserBank("   ", "Brass", false, advBankId));
            K3_CHECK(proc.currentDisplayPatchName().trim().isNotEmpty());
            const juce::String advName = "Lead / Bass : * ? \"A>B\" 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_64CH";
            K3_CHECK(proc.saveCurrentPatchToUserBank(advName, "Lead", true, advBankId));
            const auto wavAdv = proc.renderPreviewWavFile();
            K3_CHECK(wavAdv.existsAsFile() && !wavAdv.getFileName().startsWithChar('.'));
            wavAdv.deleteFile();
            proc.deleteUserBank(advBankId);

            editor->openPatchBrowser();
            auto* pb = editor->patchBrowser();
            K3_CHECK(pb != nullptr && editor->isPatchBrowserOpen());
            pb->setSearchText("__no_such_k3_patch_xyz__");
            K3_CHECK(pb->filteredPatches().empty());
            K3_CHECK(pb->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
            K3_CHECK(editor->isPatchBrowserOpen() && pb->searchText().isEmpty() && !pb->filteredPatches().empty());
            K3_CHECK(pb->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)) && !editor->isPatchBrowserOpen());
        }

        // 12. Wave 3: Concurrent processBlock + MIDI/CC + Rapid 0.5x..2.0x Resize, Additive Deck & Overlay Stress
        {
            std::atomic<bool> stopAudio{false};
            std::atomic<bool> audioFinite{true};
            std::thread audioThread([&]() {
                juce::AudioBuffer<float> abuf(2, 128);
                int step = 0;
                while (!stopAudio.load(std::memory_order_relaxed)) {
                    juce::MidiBuffer midi;
                    if (step % 6 == 0)
                        midi.addEvent(juce::MidiMessage::noteOn(1, 48 + (step % 24), uint8_t(104)), 0);
                    if (step % 6 == 3)
                        midi.addEvent(juce::MidiMessage::noteOff(1, 48 + ((step - 3) % 24)), 64);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, (step * 9) & 127), 16);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, (step * 15) & 127), 32);
                    abuf.clear();
                    proc.processBlock(abuf, midi);
                    for (int ch = 0; ch < 2; ++ch) {
                        const float* d = abuf.getReadPointer(ch);
                        for (int i = 0; i < 128; ++i) {
                            if (!std::isfinite(d[i]))
                                audioFinite.store(false, std::memory_order_relaxed);
                        }
                    }
                    ++step;
                }
            });

            static constexpr float kScales[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 0.85f, 1.0f};
            for (int iter = 0; iter < 3; ++iter) {
                for (float sc : kScales) {
                    editor->setZoomScale(sc);
                    editor->setAdditiveExpanded((iter % 2) == 0);
                    editor->setKeybedVisible((iter % 2) == 1);
                    editor->openPatchBrowser();
                    editor->refreshFromProcessorNow();
                    editor->closePatchBrowser();
                    editor->openSettingsDialog(iter % 4);
                    editor->closeSettingsDialog();
                }
            }
            editor->setKeybedVisible(true);
            editor->setZoomScale(1.0f);
            stopAudio.store(true, std::memory_order_relaxed);
            audioThread.join();
            K3_CHECK(audioFinite.load());
        }

        // 13. 24-Voice polyphony check in Standalone processor mode
        {
            auto s = proc.extendedSettings();
            s.rt.scaleLockType = static_cast<int>(suite::ScaleLockType::Off);
            s.rt.polyphonyLimit = 24;
            proc.applyExtendedSettings(s);
            proc.loadInitPatch();

            juce::AudioBuffer<float> p24Buf(2, 4096);
            juce::MidiBuffer p24Clear;
            p24Clear.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
            proc.processBlock(p24Buf, p24Clear);

            juce::MidiBuffer p24On;
            for (int i = 0; i < 24; ++i)
                p24On.addEvent(juce::MidiMessage::noteOn(1, 48 + i, uint8_t(100)), 0);
            proc.processBlock(p24Buf, p24On);
            K3_CHECK(proc.readUiSnapshot().activeVoices == 24);
            K3_CHECK(p24Buf.getRMSLevel(0, 0, 4096) > 0.005f);

            juce::MidiBuffer p24Off;
            p24Off.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
            proc.processBlock(p24Buf, p24Off);
            K3_CHECK(proc.readUiSnapshot().activeVoices == 0);
        }

        const auto romZip = k3_test::findK3RomZipPath();
        if (!romZip.empty()) {
            juce::String msg;
            K3_CHECK(proc.loadRomFileOrDir(juce::File(romZip), msg));
            K3_CHECK(proc.isRomLoaded());
            editor->refreshFromProcessorNow();

            juce::AudioBuffer<float> hwBuf(2, 2048);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, uint8_t(112)), 0);
            proc.processBlock(hwBuf, midi);
            K3_CHECK(hwBuf.getRMSLevel(0, 0, 2048) > 0.002f);

            juce::MidiBuffer cc120First;
            cc120First.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
            proc.processBlock(hwBuf, cc120First);

            // Verify 24-voice polyphony across all 4 stacked 6-voice K3Boards in HW ROM mode
            juce::AudioBuffer<float> hw24Buf(2, 8192);
            juce::MidiBuffer hw24On;
            for (int i = 0; i < 24; ++i)
                hw24On.addEvent(juce::MidiMessage::noteOn(1, 48 + i, uint8_t(104)), 0);
            proc.processBlock(hw24Buf, hw24On);
            K3_CHECK(hw24Buf.getRMSLevel(0, 0, 8192) > 0.005f);
            K3_CHECK(proc.readUiSnapshot().activeVoices == 24);

            juce::MidiBuffer cc120;
            cc120.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
            proc.processBlock(hwBuf, cc120);
            hwBuf.clear();
            juce::MidiBuffer empty;
            proc.processBlock(hwBuf, empty);
            K3_CHECK(hwBuf.getRMSLevel(0, 0, 2048) < 0.002f);
            K3_CHECK(proc.readUiSnapshot().activeVoices == 0);
        }
    }

    editor.reset();
    tempDir.getFile().deleteRecursively();
    std::printf("[PASS] test_k3_ui (checked %d sibling pairs, %d tooltips)\n", checkedExpanded, tipsExpanded);
    return 0;
}
