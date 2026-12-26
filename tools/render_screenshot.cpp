// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginEditor.h"
#include "plugin/PluginProcessor.h"
#include "preset/ZetaFxb.h"

#include <juce_events/juce_events.h>
#include <juce_graphics/juce_graphics.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <iostream>
#include <memory>

namespace {

bool savePng(const juce::Image& img, const juce::File& file) {
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::FileOutputStream os(file);
    if (!os.openedOk())
        return false;
    juce::PNGImageFormat png;
    return png.writeImageToStream(img, os);
}

juce::Image renderComponent(juce::Component& comp, float scale) {
    const int pw = std::max(1, static_cast<int>(std::lround(static_cast<float>(comp.getWidth()) * scale)));
    const int ph = std::max(1, static_cast<int>(std::lround(static_cast<float>(comp.getHeight()) * scale)));
    juce::Image img(juce::Image::ARGB, pw, ph, true, juce::SoftwareImageType());
    {
        juce::Graphics g(img);
        g.addTransform(juce::AffineTransform::scale(scale));
        comp.paintEntireComponent(g, false);
    }
    return img;
}

} // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI guiInit;

    juce::String exportBankPath;
    juce::String outDirArg = "docs/screenshots";
    juce::String bashDirArg;
    bool auditOnly = false;

    for (int i = 1; i < argc; ++i) {
        const juce::String a(argv[i]);
        if (a == "--export-bank" && i + 1 < argc) {
            exportBankPath = argv[++i];
            continue;
        }
        if (a == "--out" && i + 1 < argc) {
            outDirArg = argv[++i];
            continue;
        }
        if (a == "--bash-dir" && i + 1 < argc) {
            bashDirArg = argv[++i];
            continue;
        }
        if (a == "--self-test") {
            auditOnly = true;
            continue;
        }
    }

    if (exportBankPath.isNotEmpty()) {
        const auto patches = zeta::ZetaFxb::buildAlanMBankA();
        juce::MemoryBlock mb;
        juce::String err;
        if (!zeta::ZetaFxb::saveBankFxb(patches, mb, err)) {
            std::cerr << "[FAIL] saveBankFxb: " << err << "\n";
            return 1;
        }
        const juce::File outFxb(exportBankPath);
        outFxb.getParentDirectory().createDirectory();
        if (!outFxb.replaceWithData(mb.getData(), mb.getSize())) {
            std::cerr << "[FAIL] Failed to write " << outFxb.getFullPathName() << "\n";
            return 1;
        }
        std::cout << "[OK] Exported 128-patch Alan M Bank A (" << mb.getSize()
                  << " bytes) to " << outFxb.getFullPathName() << "\n";
        if (argc == 3)
            return 0;
    }

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("openzeta_shot_" + juce::String(juce::Random::getSystemRandom().nextInt(999999)));
    tmpDir.createDirectory();

    int exitCode = 0;
    {
        zeta_plugin::ProcessorOptions opts;
        opts.disableLastSession = true;
        opts.isolatedDataDir = tmpDir;
        zeta_plugin::OpenZetaProcessor::globalDefaultOptions() = opts;

        auto proc = std::make_unique<zeta_plugin::OpenZetaProcessor>(opts);
        proc->prepareToPlay(48000.0, 256);

        // Select 4-oscillator dual-filter Stack patch #17 ("LD I Am Sawtooth") and showcase live FFT waveshaping + Dual 36 dB Separation!
        proc->selectBankPatch("alan_m_bank_a", 17);
        if (auto* uOn = proc->apvts().getParameter(suite::kParamUnisonOn))
            uOn->setValueNotifyingHost(1.0f);
        if (auto* f1t = proc->apvts().getParameter("flt1_type"))
            f1t->setValueNotifyingHost(f1t->convertTo0to1(3.0f)); // 36dB LPF
        if (auto* f1c = proc->apvts().getParameter("flt1_cutoff"))
            f1c->setValueNotifyingHost(0.62f);
        if (auto* sep = proc->apvts().getParameter("flt1_sep"))
            sep->setValueNotifyingHost(sep->convertTo0to1(0.38f));
        if (auto* res = proc->apvts().getParameter("flt1_reso"))
            res->setValueNotifyingHost(res->convertTo0to1(0.56f));
        if (auto* f2t = proc->apvts().getParameter("flt2_type"))
            f2t->setValueNotifyingHost(f2t->convertTo0to1(7.0f)); // 24dB BPF twin-peak
        if (auto* f2c = proc->apvts().getParameter("flt2_cutoff"))
            f2c->setValueNotifyingHost(0.72f);
        if (auto* f2r = proc->apvts().getParameter("flt2_reso"))
            f2r->setValueNotifyingHost(0.48f);
        if (auto* f2s = proc->apvts().getParameter("flt2_sep"))
            f2s->setValueNotifyingHost(f2s->convertTo0to1(-0.34f));
        if (auto* warp = proc->apvts().getParameter("osc1_shp1"))
            warp->setValueNotifyingHost(warp->convertTo0to1(0.24f));
        if (auto* drv = proc->apvts().getParameter("osc1_shp5"))
            drv->setValueNotifyingHost(drv->convertTo0to1(0.32f));
        if (auto* wv = proc->apvts().getParameter("osc1_shp6"))
            wv->setValueNotifyingHost(wv->convertTo0to1(0.18f));
        if (auto* distM = proc->apvts().getParameter("dist_mode"))
            distM->setValueNotifyingHost(distM->convertTo0to1(2.0f)); // Tube Drive
        if (auto* distD = proc->apvts().getParameter("dist_drive"))
            distD->setValueNotifyingHost(0.28f);
        if (auto* compM = proc->apvts().getParameter("comp_mode"))
            compM->setValueNotifyingHost(compM->convertTo0to1(2.0f)); // Mid Comp
        if (auto* cab = proc->apvts().getParameter("cab_sim"))
            cab->setValueNotifyingHost(cab->convertTo0to1(2.0f));
        if (auto* xyx = proc->apvts().getParameter("xy_x"))
            xyx->setValueNotifyingHost(0.64f);
        if (auto* xyy = proc->apvts().getParameter("xy_y"))
            xyy->setValueNotifyingHost(0.72f);

        // Run a warm-up audio block so FFT wavetable mipmaps & scopes populate live data
        juce::AudioBuffer<float> audio(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 48, static_cast<juce::uint8>(110)), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 55, static_cast<juce::uint8>(108)), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(112)), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 63, static_cast<juce::uint8>(106)), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(108)), 0);
        proc->processBlock(audio, midi);

        const uint64_t heldLo = (1ull << 48) | (1ull << 55) | (1ull << 60) | (1ull << 63);
        const uint64_t heldHi = (1ull << (67 - 64));
        proc->setShowcaseState(heldLo, heldHi, 9800, 74);

        auto editor = std::make_unique<zeta_plugin::OpenZetaEditor>(*proc);
        const juce::String auditErr = editor->runGeometryAndTooltipAudit();
        if (auditErr.isNotEmpty()) {
            std::cerr << "[FAIL] UI Geometry/Tooltip Audit: " << auditErr << "\n";
            exitCode = 1;
        } else {
            std::cout << "[OK] UI Geometry & Tooltip Audit passed (0 overlaps across both views)\n";
        }

        if (!auditOnly && exitCode == 0) {
            const juce::File outDir(outDirArg);
            outDir.createDirectory();

            // 1. Render main Synth & Waveshaper cockpit -> preview.png
            editor->setKeyboardVisible(true);
            editor->setWorkstationTab(0);
            editor->setSize(zeta_plugin::OpenZetaEditor::kLogicalW,
                            zeta_plugin::OpenZetaEditor::kLogicalHWithKeys);
            editor->resized();
            editor->refreshFromProcessorNow();
            if (!savePng(renderComponent(*editor, 1.5f), outDir.getChildFile("preview.png"))) {
                std::cerr << "[FAIL] Could not save preview.png\n";
                exitCode = 1;
            }

            // 2. Render 16-Row Mod Matrix + 6-Stage FX + 7-Band Graphic EQ / Simulator -> matrix_fx.png
            editor->setWorkstationTab(1);
            editor->resized();
            editor->refreshFromProcessorNow();
            if (!savePng(renderComponent(*editor, 1.5f), outDir.getChildFile("matrix_fx.png"))) {
                std::cerr << "[FAIL] Could not save matrix_fx.png\n";
                exitCode = 1;
            }

            if (bashDirArg.isNotEmpty()) {
                const juce::File bDir(bashDirArg);
                bDir.createDirectory();

                editor->setZoomScale(1.0f);
                editor->setKeyboardVisible(true);
                editor->setWorkstationTab(0);
                editor->refreshFromProcessorNow();
                savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_synth_100.png"));

                editor->setWorkstationTab(1);
                editor->refreshFromProcessorNow();
                savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_matrix_fx_100.png"));

                editor->setKeyboardVisible(false);
                editor->setWorkstationTab(0);
                editor->refreshFromProcessorNow();
                savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_synth_nokeys_100.png"));

                editor->setKeyboardVisible(true);
                editor->openPatchBrowser();
                savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_patch_browser_100.png"));
                editor->closePatchBrowser();

                editor->openSettingsDialog();
                static constexpr const char* kTabNames[6] = {"audio", "midi", "tuning", "interface", "postfx", "guide"};
                for (int t = 0; t < 6; ++t) {
                    editor->setSettingsTabIndex(t);
                    savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_settings_" + juce::String(kTabNames[t]) + "_100.png"));
                }
                editor->closeSettingsDialog();

                editor->setZoomScale(0.75f);
                editor->setWorkstationTab(0);
                editor->refreshFromProcessorNow();
                savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_synth_075.png"));

                editor->setWorkstationTab(1);
                editor->refreshFromProcessorNow();
                savePng(renderComponent(*editor, 1.0f), bDir.getChildFile("zeta_matrix_fx_075.png"));
            }

            std::cout << "[OK] Rendered preview.png and matrix_fx.png to " << outDir.getFullPathName() << "\n";
        }
    }

    tmpDir.deleteRecursively();
    return exitCode;
}
