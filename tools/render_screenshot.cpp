// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginEditor.h"
#include "plugin/PluginProcessor.h"
#include "../tests/DumpPath.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <cstdio>
#include <memory>

namespace {

bool saveComponentPng(juce::Component& comp, const juce::File& outFile) {
    const auto bounds = comp.getLocalBounds();
    if (bounds.isEmpty())
        return false;
    juce::Image img = comp.createComponentSnapshot(bounds, true, 1.0f);
    outFile.getParentDirectory().createDirectory();
    if (outFile.existsAsFile())
        outFile.deleteFile();
    juce::FileOutputStream stream(outFile);
    if (!stream.openedOk())
        return false;
    juce::PNGImageFormat png;
    return png.writeImageToStream(img, stream);
}

} // namespace

int main(int argc, char* argv[]) {
    juce::ScopedJuceInitialiser_GUI juceInit;

    juce::File outPreview = juce::File::getCurrentWorkingDirectory().getChildFile("docs/screenshots/preview.png");
    juce::File outAdditive = juce::File::getCurrentWorkingDirectory().getChildFile("docs/screenshots/additive_deck.png");
    juce::String bashDirArg;
    int posIdx = 0;
    for (int i = 1; i < argc; ++i) {
        const juce::String a(argv[i]);
        if (a == "--bash-dir" && i + 1 < argc) {
            bashDirArg = argv[++i];
            continue;
        }
        if (posIdx == 0)
            outPreview = juce::File::getCurrentWorkingDirectory().getChildFile(a);
        else if (posIdx == 1)
            outAdditive = juce::File::getCurrentWorkingDirectory().getChildFile(a);
        ++posIdx;
    }

    juce::TemporaryFile tempDir;
    tempDir.getFile().createDirectory();

    k3_plugin::ProcessorOptions opts;
    opts.disableRomAutoDiscovery = true;
    opts.disableLastSession = true;
    opts.isolatedDataDir = tempDir.getFile();

    k3_plugin::OpenAMK3Processor proc(opts);
    proc.prepareToPlay(48000.0, 256);

    // Load authentic 5-ROM K3 archive when available so badge displays HW 8031 5-ROM
    const std::string romZip = k3_test::findK3RomZipPath();
    if (!romZip.empty()) {
        juce::String msg;
        proc.loadRomFileOrDir(juce::File(romZip), msg);
    }

    // Engage Analog Unison on front panel for visual richness
    if (auto* uOn = proc.apvts().getParameter(suite::kParamUnisonOn))
        uOn->setValueNotifyingHost(1.0f);
    if (auto* uVoices = proc.apvts().getParameter(suite::kParamUnisonVoices))
        uVoices->setValueNotifyingHost(uVoices->convertTo0to1(6.0f));

    // Select a rich hybrid poly patch and stage a lit Cmaj9 chord + live scope trace
    proc.selectBankPatch("k3_alan_m_a", 0);
    auto showcasePatch = proc.buildPatchFromApvts();
    const uint64_t heldLo = (1ULL << 48) | (1ULL << 55) | (1ULL << 60); // C3, G3, C4
    const uint64_t heldHi = (1ULL << (64 - 64)) | (1ULL << (67 - 64)) | (1ULL << (71 - 64)); // E4, G4, B4
    const auto vocalHarms = k3::makeAdditivePreset(k3::AdditivePreset::VocalFormant);
    proc.setShowcaseState(showcasePatch, &vocalHarms, heldLo, heldHi, 8900, 46, true);

    std::unique_ptr<k3_plugin::OpenAMK3Editor> editor(
        static_cast<k3_plugin::OpenAMK3Editor*>(proc.createEditor()));
    editor->setZoomScale(1.0f);
    editor->setAdditiveExpanded(false);
    editor->refreshFromProcessorNow();

    if (!saveComponentPng(*editor, outPreview)) {
        std::fprintf(stderr, "Failed to render %s\n", outPreview.getFullPathName().toRawUTF8());
        return 1;
    }
    std::printf("Wrote %s (%dx%d)\n",
                outPreview.getFullPathName().toRawUTF8(),
                editor->getWidth(),
                editor->getHeight());

    // Switch OSC 1 to Wave 32 (User Additive) & expand the 128-Harmonic Additive Drawbar Deck (1180x940)
    showcasePatch.osc1Wave = 32;
    proc.setShowcaseState(showcasePatch, &vocalHarms, heldLo, heldHi, 8900, 54, true);
    editor->setAdditiveExpanded(true);
    editor->refreshFromProcessorNow();

    if (!saveComponentPng(*editor, outAdditive)) {
        std::fprintf(stderr, "Failed to render %s\n", outAdditive.getFullPathName().toRawUTF8());
        return 1;
    }
    std::printf("Wrote %s (%dx%d)\n",
                outAdditive.getFullPathName().toRawUTF8(),
                editor->getWidth(),
                editor->getHeight());

    if (bashDirArg.isNotEmpty()) {
        const juce::File bDir(bashDirArg);
        bDir.createDirectory();

        editor->setZoomScale(1.0f);
        editor->setKeybedVisible(true);
        editor->setAdditiveExpanded(false);
        editor->refreshFromProcessorNow();
        saveComponentPng(*editor, bDir.getChildFile("k3_standard_100.png"));

        editor->setAdditiveExpanded(true);
        editor->refreshFromProcessorNow();
        saveComponentPng(*editor, bDir.getChildFile("k3_additive_100.png"));

        editor->setKeybedVisible(false);
        editor->setAdditiveExpanded(false);
        editor->refreshFromProcessorNow();
        saveComponentPng(*editor, bDir.getChildFile("k3_nokeys_100.png"));

        editor->setKeybedVisible(true);
        editor->openPatchBrowser();
        saveComponentPng(*editor, bDir.getChildFile("k3_patch_browser_100.png"));
        editor->closePatchBrowser();

        editor->openSettingsDialog();
        static constexpr const char* kTabNames[6] = {"audio", "midi", "tuning", "interface", "postfx", "guide"};
        for (int t = 0; t < 6; ++t) {
            editor->setSettingsTabIndex(t);
            saveComponentPng(*editor, bDir.getChildFile("k3_settings_" + juce::String(kTabNames[t]) + "_100.png"));
        }
        editor->closeSettingsDialog();

        editor->setAdditiveExpanded(true);
        editor->setZoomScale(0.75f);
        editor->refreshFromProcessorNow();
        saveComponentPng(*editor, bDir.getChildFile("k3_additive_075.png"));
    }

    editor.reset();
    tempDir.getFile().deleteRecursively();
    return 0;
}
