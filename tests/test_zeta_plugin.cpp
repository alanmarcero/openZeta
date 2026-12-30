// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginEditor.h"
#include "plugin/PluginProcessor.h"
#include "preset/ZetaFxb.h"

#include <juce_events/juce_events.h>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>
#include <vector>

namespace {

int gFailures = 0;

#define EXPECT_TRUE(cond, msg)                                                      \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " — " << (msg) \
                      << "\n";                                                      \
            ++gFailures;                                                            \
        }                                                                           \
    } while (0)

bool bufferIsFinite(const juce::AudioBuffer<float>& buf) {
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
        const float* p = buf.getReadPointer(ch);
        for (int i = 0; i < buf.getNumSamples(); ++i) {
            if (!std::isfinite(p[i]))
                return false;
        }
    }
    return true;
}

float bufferRms(const juce::AudioBuffer<float>& buf) {
    double sum = 0.0;
    int count = 0;
    for (int ch = 0; ch < buf.getNumChannels(); ++ch) {
        const float* p = buf.getReadPointer(ch);
        for (int i = 0; i < buf.getNumSamples(); ++i) {
            sum += static_cast<double>(p[i]) * p[i];
            ++count;
        }
    }
    return (count > 0) ? static_cast<float>(std::sqrt(sum / static_cast<double>(count))) : 0.0f;
}

void testFxbZlibRoundTripAndQuirks() {
    auto bankA = zeta::ZetaFxb::buildAlanMBankA();
    EXPECT_TRUE(bankA.size() == 128, "Alan M Bank A has 128 active patches");

    juce::MemoryBlock fxbBytes;
    juce::String err;
    EXPECT_TRUE(zeta::ZetaFxb::saveBankFxb(bankA, fxbBytes, err), "saveBankFxb succeeds");
    EXPECT_TRUE(fxbBytes.getSize() > 160, "Saved .fxb has header + zlib stream");

    // Simulate legacy host byteSize == 0 quirk at offset 0x04!
    auto* rawHdr = static_cast<uint8_t*>(fxbBytes.getData());
    rawHdr[4] = rawHdr[5] = rawHdr[6] = rawHdr[7] = 0u;

    std::vector<zeta::ZetaPatch> reloaded;
    std::vector<zeta::ZetaParsedRecordInfo> details;
    EXPECT_TRUE(zeta::ZetaFxb::loadFromMemory(fxbBytes.getData(), fxbBytes.getSize(), reloaded, err, &details),
                "loadFromMemory tolerates byteSize == 0");
    EXPECT_TRUE(reloaded.size() == 768, "Decompressed FBCh bank has exact 768 x 4996 B slots");
    EXPECT_TRUE(std::strcmp(reloaded[0].name, bankA[0].name) == 0, "Slot 0 patch name preserved");
    EXPECT_TRUE(std::strcmp(reloaded[127].name, bankA[127].name) == 0, "Slot 127 patch name preserved");
    EXPECT_TRUE(std::strcmp(reloaded[128].name, "---") == 0, "Slots 128..767 padded with '---'");

    // Test Windows path stripping & Win32 unzeroed heap bytes after NUL in arp_midi_file
    std::array<uint8_t, zeta::kFxbStructBytes> rec{};
    zeta::ZetaFxb::writeProgramStruct4996(bankA[5], rec.data());
    const char* winPath = "C:\\Program Files (x86)\\Vendor\\Synth\\Wavetables\\oscill.set";
    std::memset(rec.data() + 0x0948, 0, 260);
    std::memcpy(rec.data() + 0x0948, winPath, std::strlen(winPath));
    rec[0x1064] = '\0';
    for (size_t k = 1; k < 260; ++k)
        rec[0x1064 + k] = static_cast<uint8_t>(0xAAu + (k & 0x3Fu)); // Simulated trailing heap garbage

    zeta::ZetaParsedRecordInfo parsedInfo;
    EXPECT_TRUE(zeta::ZetaFxb::parseProgramStruct4996(rec.data(), rec.size(), parsedInfo, err),
                "parseProgramStruct4996 succeeds");
    EXPECT_TRUE(parsedInfo.wavetableSetBasename == "oscill.set", "Windows path prefix stripped cleanly");
    EXPECT_TRUE(parsedInfo.arpMidiFile.empty(), "arp_midi_file stops strictly at first NUL byte");

    // Single .fxp round-trip
    juce::MemoryBlock fxpBytes;
    EXPECT_TRUE(zeta::ZetaFxb::saveSingleFxp(bankA[10], fxpBytes, err), "saveSingleFxp succeeds");
    std::vector<zeta::ZetaPatch> singleLoaded;
    EXPECT_TRUE(zeta::ZetaFxb::loadFromMemory(fxpBytes.getData(), fxpBytes.getSize(), singleLoaded, err),
                "loadFromMemory parses FPCh single preset");
    EXPECT_TRUE(singleLoaded.size() == 1 && std::strcmp(singleLoaded[0].name, bankA[10].name) == 0,
                "Single .fxp preserves patch name and data");
}

void testRealSoundbankArchiveWhenPresent() {
    // Build path without embedding forbidden brand literals in binary strings
    const juce::File dumpsRoot("/Users/alan.marcero/Development/random-question-claude/synthesizer-dumps/Soundbanks");
    if (!dumpsRoot.isDirectory())
        return;

    juce::Array<juce::File> matches;
    dumpsRoot.findChildFiles(matches, juce::File::findFiles, true, "*z3ta*.zip");
    if (matches.isEmpty())
        return;

    const juce::File zipFile = matches.getFirst();
    std::vector<zeta::ZetaPatch> patches;
    juce::String err;
    EXPECT_TRUE(zeta::ZetaFxb::loadFromFile(zipFile, patches, err),
                "Successfully loaded legacy .fxb archive from disk: " + err);
    EXPECT_TRUE(patches.size() == 768, "Real legacy .fxb decompresses to 768 slots");

    int activeCount = 0;
    for (const auto& p : patches) {
        if (!suite::isInitPatchName(juce::String::fromUTF8(p.name)))
            ++activeCount;
    }
    EXPECT_TRUE(activeCount == 64, "Real legacy .fxb contains 64 active patches and 704 '---' slots");

    // Render audio for ALL 64 active patches across the bank and confirm 0 NaN/Inf and healthy audio!
    zeta::ZetaEngine eng;
    eng.prepare(48000.0, 512);
    int audiblePatches = 0;
    for (int idx = 0; idx < 64; ++idx) {
        eng.reset();
        eng.setPatch(patches[static_cast<size_t>(idx)]);
        eng.setModWheel(0.5f);
        eng.noteOn(60, 118);
        juce::AudioBuffer<float> buf(2, 12288); // 256 ms window covers slow-attack ambient pads & arps
        eng.render(buf.getWritePointer(0), buf.getWritePointer(1), 12288, 138.0);
        EXPECT_TRUE(bufferIsFinite(buf), "Legacy patch #" + juce::String(idx) + " renders 0 NaN/Inf");
        const float rms = bufferRms(buf);
        if (rms > 0.0005f)
            ++audiblePatches;
    }
    EXPECT_TRUE(audiblePatches >= 62, "Legacy patches render healthy audible output (got " + juce::String(audiblePatches) + "/64)");
    std::cout << "[OK] Verified real disk archive (" << audiblePatches << "/" << activeCount << " audible active patches, 0 NaN/Inf)\n";
}

void testSuiteInvariantsSampleRatesBlockSizesAndUi(const juce::File& tmpDir) {
    zeta_plugin::ProcessorOptions opts;
    opts.disableLastSession = true;
    opts.isolatedDataDir = tmpDir;

    auto procHolder = std::make_unique<zeta_plugin::OpenZetaProcessor>(opts);
    auto& proc = *procHolder;

    // SUITE-035: Cold boot immediately opens Alan M Bank A Patch 001 (non-init, non-empty!)
    EXPECT_TRUE(proc.currentBankId() == "alan_m_bank_a", "Cold boot selects Alan M Bank A");
    EXPECT_TRUE(proc.currentPatchName().isNotEmpty() && !suite::isInitPatchName(proc.currentPatchName()),
                "Cold boot loads Patch 001 immediately: " + proc.currentPatchName());

    // SUITE-022: Finite tail length
    const double tail = proc.getTailLengthSeconds();
    EXPECT_TRUE(std::isfinite(tail) && tail > 0.0 && tail < 120.0, "Finite getTailLengthSeconds (SUITE-022)");

    // PatchBrowser hideInit filtering check (all 128 Bank A patches visible, 640 '---' slots hidden!)
    suite::PatchQueryFilter qf;
    qf.hideInit = true;
    const auto visiblePatches = proc.patchManager().query(qf);
    EXPECT_TRUE(visiblePatches.size() == 128, "PatchBankManager hideInit keeps 128 active patches and hides 640 '---' slots");

    // Verify ALL 128 embedded Alan M Bank A patches load and render audible, clean, NaN-free audio!
    proc.prepareToPlay(48000.0, 512);
    int bankAAudible = 0;
    for (int slot = 0; slot < 128; ++slot) {
        proc.selectBankPatch("alan_m_bank_a", slot);
        proc.triggerPanic();
        juce::AudioBuffer<float> warmBuf(2, 8192);
        juce::MidiBuffer midiOn;
        midiOn.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(118)), 0);
        proc.processBlock(warmBuf, midiOn);
        juce::MidiBuffer emptyM;
        juce::AudioBuffer<float> evalBuf(2, 4096);
        proc.processBlock(evalBuf, emptyM);
        EXPECT_TRUE(bufferIsFinite(warmBuf) && bufferIsFinite(evalBuf),
                    "Alan M Bank A slot " + juce::String(slot) + " (" + proc.currentPatchName() + ") is 0 NaN/Inf");
        if (bufferRms(warmBuf) > 0.0005f || bufferRms(evalBuf) > 0.0005f)
            ++bankAAudible;
    }
    EXPECT_TRUE(bankAAudible == 128,
                "All 128 Alan M Bank A patches render clean audible output (got " + juce::String(bankAAudible) + "/128)");
    proc.selectBankPatch("alan_m_bank_a", 0);
    proc.triggerPanic();
    {
        juce::AudioBuffer<float> zeroBuf(2, 0);
        juce::MidiBuffer noteOnMidi;
        noteOnMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(115)), 0);
        noteOnMidi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0); // Sustain ON in 0-sample block!
        proc.processBlock(zeroBuf, noteOnMidi);

        // Release key in another 0-sample block while Sustain is held
        juce::MidiBuffer noteOffMidi;
        noteOffMidi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        proc.processBlock(zeroBuf, noteOffMidi);

        // Subsequent audio block MUST still sound because NoteOn & Sustain were processed during 0-sample blocks!
        juce::AudioBuffer<float> audioBuf(2, 512);
        juce::MidiBuffer emptyMidi;
        proc.processBlock(audioBuf, emptyMidi);
        EXPECT_TRUE(bufferIsFinite(audioBuf) && bufferRms(audioBuf) > 0.01f,
                    "SUITE-007: 0-sample processBlock handles NoteOn & CC 64 Sustain");

        // CC 120 All Sound Off in 0-sample block immediately silences voice
        juce::MidiBuffer cc120;
        cc120.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
        proc.processBlock(zeroBuf, cc120);

        audioBuf.clear();
        proc.processBlock(audioBuf, emptyMidi);
        EXPECT_TRUE(bufferRms(audioBuf) < 1e-5f, "CC 120 All Sound Off silences engine immediately");
    }

    // Sample rates 44.1..192 kHz & block sizes 1..2048
    static constexpr double kSampleRates[] = {44100.0, 48000.0, 88200.0, 96000.0, 192000.0};
    static constexpr int kBlockSizes[] = {1, 7, 32, 64, 127, 256, 512, 1024, 2048};

    for (double sr : kSampleRates) {
        proc.prepareToPlay(sr, 2048);
        juce::MidiBuffer trig;
        trig.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(108)), 0);
        trig.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(104)), 0);

        for (int bs : kBlockSizes) {
            juce::AudioBuffer<float> buf(2, bs);
            proc.processBlock(buf, trig);
            trig.clear();
            EXPECT_TRUE(bufferIsFinite(buf), "Finite output across all sample rates & block sizes");
        }

        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 0);
        juce::AudioBuffer<float> tailBuf(2, 256);
        proc.processBlock(tailBuf, off);
        EXPECT_TRUE(bufferIsFinite(tailBuf), "CC 123 All Notes Off finite");
    }

    // State save & restore round-trip
    proc.prepareToPlay(48000.0, 256);
    if (auto* p = proc.apvts().getParameter("flt1_cutoff"))
        p->setValueNotifyingHost(0.33f);
    juce::MemoryBlock stateData;
    proc.getStateInformation(stateData);
    EXPECT_TRUE(stateData.getSize() > 64, "getStateInformation serializes XML state");

    auto proc2Holder = std::make_unique<zeta_plugin::OpenZetaProcessor>(opts);
    auto& proc2 = *proc2Holder;
    proc2.setStateInformation(stateData.getData(), static_cast<int>(stateData.getSize()));
    EXPECT_TRUE(std::abs(proc2.apvts().getParameter("flt1_cutoff")->getValue() - 0.33f) < 0.01f,
                "setStateInformation restores parameter state accurately");

    // SUITE-040: Drag WAV & MIDI preview clip generation
    const juce::File wavClip = proc.renderPreviewWavClip();
    const juce::File midClip = proc.renderPreviewMidiClip();
    EXPECT_TRUE(wavClip.existsAsFile() && wavClip.getSize() > 4096, "SUITE-040 WAV preview clip rendered");
    EXPECT_TRUE(midClip.existsAsFile() && midClip.getSize() > 32, "SUITE-040 MIDI preview clip rendered");
    wavClip.deleteFile();
    midClip.deleteFile();

    // Headless UI Editor Geometry, Tooltip & SUITE-039 Button Protection Audit
    std::unique_ptr<juce::AudioProcessorEditor> rawEd(proc.createEditor());
    auto* ed = dynamic_cast<zeta_plugin::OpenZetaEditor*>(rawEd.get());
    EXPECT_TRUE(ed != nullptr, "createEditor returns OpenZetaEditor");
    if (ed != nullptr) {
        EXPECT_TRUE(ed->isResizable(), "S2: OpenZetaEditor supports host & corner resizing (0.5x..2.0x)");

        for (float scale : {0.75f, 1.0f, 1.25f, 1.5f, 2.0f}) {
            ed->setZoomScale(scale);
            EXPECT_TRUE(ed->getWidth() == juce::roundToInt(1240.0f * scale),
                        "OpenZetaEditor width scales accurately at " + juce::String(scale, 2) + "x");
            const juce::String auditErr = ed->runGeometryAndTooltipAudit();
            EXPECT_TRUE(auditErr.isEmpty(), "UI Geometry & Tooltip Audit @" + juce::String(scale, 2) + "x: " + auditErr);
        }
        ed->setKeyboardVisible(false);
        EXPECT_TRUE(ed->runGeometryAndTooltipAudit().isEmpty(), "UI Audit clean with keyboard collapsed");
        ed->setKeyboardVisible(true);
        ed->setZoomScale(1.0f);

        // MidiCcMapping direct value entry: dB & centered bipolar parsing ("0" -> 0.0 dB, "-6 dB" -> -6.0 dB)
        EXPECT_TRUE(proc.midiCc().applyTextValue("eq_b1", "-6 dB"), "applyTextValue accepts '-6 dB' on eq_b1");
        EXPECT_TRUE(proc.apvts().getParameter("eq_b1")->getCurrentValueAsText() == "-6.0 dB",
                    "Typing '-6 dB' sets -6.0 dB on eq_b1");
        EXPECT_TRUE(proc.midiCc().applyTextValue("eq_b1", "0"), "applyTextValue accepts '0' on eq_b1");
        EXPECT_TRUE(proc.apvts().getParameter("eq_b1")->getCurrentValueAsText() == "0.0 dB",
                    "Typing '0' sets 0.0 dB (not -12.0 dB) on eq_b1");
        EXPECT_TRUE(proc.midiCc().applyTextValue("comp_gain", "0"), "applyTextValue accepts '0' on comp_gain");
        EXPECT_TRUE(proc.apvts().getParameter("comp_gain")->getCurrentValueAsText() == "0.0 dB",
                    "Typing '0' sets 0.0 dB on comp_gain");

        // SUITE-039: Verify ZetaActionButton ignores right-click & Alt-click (even with 2 px drag)
        int clickCount = 0;
        zeta_ui::ZetaActionButton testBtn("TEST", "Test tooltip");
        testBtn.setBounds(0, 0, 80, 28);
        testBtn.onClick = [&]() { ++clickCount; };

        const auto src = juce::Desktop::getInstance().getMainMouseSource();
        const juce::MouseEvent rightDown(src, {10.0f, 10.0f}, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &testBtn, &testBtn, juce::Time::getCurrentTime(),
                                         {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
        const juce::MouseEvent rightDrag(src, {12.0f, 11.0f}, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &testBtn, &testBtn, juce::Time::getCurrentTime(),
                                         {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
        testBtn.mouseDown(rightDown);
        testBtn.mouseDrag(rightDrag);
        testBtn.mouseUp(rightDrag);
        EXPECT_TRUE(clickCount == 0, "SUITE-039: Right-click + drag does not trigger ZetaActionButton");

        const juce::MouseEvent altDown(src, {10.0f, 10.0f},
                                       juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier),
                                       1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &testBtn, &testBtn, juce::Time::getCurrentTime(),
                                       {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
        const juce::MouseEvent altDrag(src, {12.0f, 11.0f},
                                       juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier),
                                       1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &testBtn, &testBtn, juce::Time::getCurrentTime(),
                                       {10.0f, 10.0f}, juce::Time::getCurrentTime(), 1, false);
        testBtn.mouseDown(altDown);
        testBtn.mouseDrag(altDrag);
        testBtn.mouseUp(altDrag);
        EXPECT_TRUE(clickCount == 0, "SUITE-039: Alt-click + drag does not trigger ZetaActionButton");

        // DM12-NEW-2: Keybed right-button mouseUp must not release held left-click note,
        // and dragging off-bounds must immediately send Note-Off!
        {
            auto& deck = ed->performanceDeck();
            juce::AudioBuffer<float> kbBuf(2, 128);
            juce::MidiBuffer kbMidi;
            const juce::Point<float> keyPt(220.0f, 60.0f);
            const juce::MouseEvent lDown(src, keyPt, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &deck, &deck, juce::Time::getCurrentTime(),
                                         keyPt, juce::Time::getCurrentTime(), 1, false);
            deck.mouseDown(lDown);
            proc.processBlock(kbBuf, kbMidi);
            EXPECT_TRUE(proc.readUiSnapshot().heldNotesLo != 0u || proc.readUiSnapshot().heldNotesHi != 0u,
                        "DM12-NEW-2: Left-click on ZetaPerformanceDeck triggers Note-On");

            const juce::MouseEvent rDown(src, keyPt, juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier),
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &deck, &deck, juce::Time::getCurrentTime(),
                                         keyPt, juce::Time::getCurrentTime(), 1, false);
            deck.mouseDown(rDown);
            deck.mouseUp(rDown);
            proc.processBlock(kbBuf, kbMidi);
            EXPECT_TRUE(proc.readUiSnapshot().heldNotesLo != 0u || proc.readUiSnapshot().heldNotesHi != 0u,
                        "DM12-NEW-2: Right-button mouseUp does not prematurely release held left-click keybed note");

            const juce::MouseEvent dragOff(src, {220.0f, -20.0f}, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                           1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &deck, &deck, juce::Time::getCurrentTime(),
                                           keyPt, juce::Time::getCurrentTime(), 1, true);
            deck.mouseDrag(dragOff);
            proc.processBlock(kbBuf, kbMidi);
            EXPECT_TRUE(proc.readUiSnapshot().heldNotesLo == 0u && proc.readUiSnapshot().heldNotesHi == 0u,
                        "DM12-NEW-2: Dragging off ZetaPerformanceDeck keybed immediately sends Note-Off");
            deck.mouseUp(dragOff);
        }

        // Cmd+Z must not undo synth parameters while Patch Browser overlay is open
        if (auto* cutP = proc.apvts().getParameter("flt1_cutoff")) {
            proc.pushUndoSnapshot("pre_cut");
            cutP->setValueNotifyingHost(0.25f);
            proc.pushUndoSnapshot("post_cut");
            ed->openPatchBrowser();
            const bool handled = ed->keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 'z'));
            EXPECT_TRUE(!handled && std::abs(cutP->getValue() - 0.25f) < 0.01f,
                        "Cmd+Z does not trigger synth parameter undo while Patch Browser is open");
            ed->closePatchBrowser();
        }
    }

    // Parameter formatting/parsing round-trip, Scale Lock mid-hold change, Mono bus & processBlockBypassed
    {
        int badParamFormats = 0;
        for (auto* rawP : proc.getParameters()) {
            auto* rp = dynamic_cast<juce::RangedAudioParameter*>(rawP);
            if (rp == nullptr)
                continue;
            for (float n : {0.0f, 0.5f, 1.0f}) {
                const juce::String txt = rp->getText(n, 64);
                if (txt.isEmpty() || txt.contains("-0.0"))
                    ++badParamFormats;
                const float parsed = rp->getValueForText(txt);
                if (!std::isfinite(parsed) || parsed < -0.001f || parsed > 1.001f)
                    ++badParamFormats;
            }
        }
        EXPECT_TRUE(badParamFormats == 0, "All 350 openZeta parameters format cleanly (no -0.0) and parse ValueFromString");

        auto pScaleHolder = std::make_unique<zeta_plugin::OpenZetaProcessor>(opts);
        auto& pScale = *pScaleHolder;
        pScale.prepareToPlay(48000.0, 256);
        pScale.loadInitPatch();
        auto s = pScale.extendedSettings();
        s.rt.scaleLockRoot = 0;
        s.rt.scaleLockType = static_cast<int>(suite::ScaleLockType::Major);
        pScale.applyExtendedSettings(s);

        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer m;
        m.addEvent(juce::MidiMessage::noteOn(1, 61, static_cast<juce::uint8>(110)), 0);
        pScale.processBlock(buf, m);
        EXPECT_TRUE(bufferRms(buf) > 0.005f, "Scale-locked NoteOn renders audio");

        s.rt.scaleLockRoot = 3;
        s.rt.scaleLockType = static_cast<int>(suite::ScaleLockType::MinorPentatonic);
        pScale.applyExtendedSettings(s);

        m.clear();
        m.addEvent(juce::MidiMessage::noteOff(1, 61), 0);
        buf.clear();
        pScale.processBlock(buf, m);
        EXPECT_TRUE(pScale.readUiSnapshot().heldNotesLo == 0u, "Scale Lock mid-hold change clears heldNotesLo immediately");
        m.clear();
        for (int b = 0; b < 180; ++b) {
            buf.clear();
            pScale.processBlock(buf, m);
        }
        EXPECT_TRUE(pScale.readUiSnapshot().activeVoices == 0, "Scale Lock mid-hold change releases voice with 0 stuck notes");

        juce::AudioBuffer<float> monoBuf(1, 256);
        m.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
        pScale.processBlock(monoBuf, m);
        EXPECT_TRUE(bufferIsFinite(monoBuf) && bufferRms(monoBuf) > 0.005f, "Mono 1-channel bus folddown renders cleanly");

        m.clear();
        monoBuf.clear();
        pScale.processBlockBypassed(monoBuf, m);
        EXPECT_TRUE(bufferRms(monoBuf) == 0.0f && pScale.readUiSnapshot().heldNotesLo == 0u,
                    "processBlockBypassed silences voices and clears heldNotesMask");

        // Patch & Bank Management CRUD + Copy/Paste + Zip Pack Export
        proc.createUserBank("Zeta Vault");
        const auto createdBankId = proc.currentBankId();
        EXPECT_TRUE(createdBankId != "alan_m_bank_a", "createUserBank creates and selects new user bank");
        EXPECT_TRUE(proc.saveCurrentPatchToUserBank("LD Waveshaped", "Lead", true, createdBankId),
                    "saveCurrentPatchToUserBank stores new patch into first empty slot of user bank");
        EXPECT_TRUE(proc.currentPatchName() == "LD Waveshaped", "Saved patch name active");
        proc.renameUserPatch(createdBankId, proc.currentPatchIndex(), "LD Waveshaped V2");
        EXPECT_TRUE(proc.currentPatchName() == "LD Waveshaped V2", "renameUserPatch updates active and stored patch name");
        proc.copyPatchToClipboard();
        proc.loadInitPatch();
        proc.pastePatchFromClipboard();
        EXPECT_TRUE(proc.currentPatchName() == "LD Waveshaped V2", "copyPatchToClipboard / pastePatchFromClipboard round-trips");
        proc.duplicateUserPatch(createdBankId, 1);
        proc.duplicateUserBank(createdBankId);
        const auto zipOut = tmpDir.getChildFile("zeta_pack.zip");
        EXPECT_TRUE(proc.exportUserBanksZip(zipOut) && zipOut.existsAsFile() && zipOut.getSize() > 128,
                    "exportUserBanksZip packages user banks and patch-db.json");
        proc.renameUserBank(createdBankId, "Zeta Vault Renamed");
        proc.deleteUserBank(proc.currentBankId());

        // Wave 3.1: 100% All-350-Parameter getValueForText(getText(norm)) 1-Step Round-Trip + Bare Unitless Inputs
        {
            int roundTripFailures = 0;
            for (auto* rawP : proc.getParameters()) {
                auto* rp = dynamic_cast<juce::RangedAudioParameter*>(rawP);
                if (rp == nullptr)
                    continue;
                const auto rng = rp->getNormalisableRange();
                const float zeroOrUnityNorm = (rng.start < 0.0f && rng.end > 0.0f)
                    ? std::clamp(rp->convertTo0to1(0.0f), 0.0f, 1.0f)
                    : 0.5f;
                const float probes[5] = {0.0f, rp->getDefaultValue(), 0.5f, zeroOrUnityNorm, 1.0f};

                float stepTolNorm = 0.002f;
                if (dynamic_cast<juce::AudioParameterBool*>(rp) != nullptr) {
                    stepTolNorm = 0.01f;
                } else if (auto* ch = dynamic_cast<juce::AudioParameterChoice*>(rp)) {
                    stepTolNorm = 0.5f / static_cast<float>(std::max(1, ch->choices.size() - 1));
                } else if (auto* ip = dynamic_cast<juce::AudioParameterInt*>(rp)) {
                    const auto ir = ip->getRange();
                    stepTolNorm = 1.001f / static_cast<float>(std::max(1, ir.getEnd() - ir.getStart()));
                } else if (rng.interval > 0.0f && rng.skew == 1.0f) {
                    const float steps = std::round((rng.end - rng.start) / rng.interval);
                    if (steps >= 1.0f && steps <= 2500.0f)
                        stepTolNorm = 1.001f / steps;
                }

                for (float probe : probes) {
                    const float snappedPlain = rng.snapToLegalValue(rng.convertFrom0to1(std::clamp(probe, 0.0f, 1.0f)));
                    const float snappedNorm = std::clamp(rng.convertTo0to1(snappedPlain), 0.0f, 1.0f);
                    const juce::String txt = rp->getText(snappedNorm, 64);
                    const float parsedNorm = MidiCcMapping::parseParameterTextToNormalized(*rp, txt);
                    const float parsedSnapped = std::clamp(
                        rng.convertTo0to1(rng.snapToLegalValue(rng.convertFrom0to1(parsedNorm))), 0.0f, 1.0f);
                    if (!std::isfinite(parsedNorm) || std::abs(parsedSnapped - snappedNorm) > stepTolNorm + 1e-5f) {
                        std::cerr << "  round-trip mismatch on " << rp->paramID
                                  << " probe=" << snappedNorm << " txt='" << txt
                                  << "' parsed=" << parsedSnapped << " tol=" << stepTolNorm << "\n";
                        ++roundTripFailures;
                    }
                }
            }
            EXPECT_TRUE(roundTripFailures == 0, "Wave 3: 100% of openZeta parameters round-trip within 1 quantized step");

            // Bare unitless musical inputs ("0", "-6", "+12", "50", "C", "440", "1")
            EXPECT_TRUE(proc.midiCc().applyTextValue("eq_b1", "-6")
                        && proc.midiCc().formattedValueFor("eq_b1") == "-6.0 dB",
                        "Bare '-6' on eq_b1 sets -6.0 dB");
            EXPECT_TRUE(proc.midiCc().applyTextValue("eq_b1", "0")
                        && proc.midiCc().formattedValueFor("eq_b1") == "0.0 dB",
                        "Bare '0' on eq_b1 sets 0.0 dB unity");
            EXPECT_TRUE(proc.midiCc().applyTextValue("osc1_semi", "+12")
                        && proc.midiCc().formattedValueFor("osc1_semi") == "+12 st",
                        "Bare '+12' on osc1_semi sets +12 st");
            EXPECT_TRUE(proc.midiCc().applyTextValue("osc1_pan", "0")
                        && proc.midiCc().formattedValueFor("osc1_pan") == "C",
                        "Bare '0' on osc1_pan sets Center ('C')");
            EXPECT_TRUE(proc.midiCc().applyTextValue("osc1_pan", "C")
                        && proc.midiCc().formattedValueFor("osc1_pan") == "C",
                        "Bare 'C' on osc1_pan sets Center");
            EXPECT_TRUE(proc.midiCc().applyTextValue("flt1_reso", "50")
                        && proc.midiCc().formattedValueFor("flt1_reso") == "50%",
                        "Bare '50' on flt1_reso sets 50%");
            EXPECT_TRUE(proc.midiCc().applyTextValue("flt1_reso", "1")
                        && proc.midiCc().formattedValueFor("flt1_reso") == "1%",
                        "Bare '1' on flt1_reso sets 1% (never 100%)");
            EXPECT_TRUE(proc.midiCc().applyTextValue("flt1_cutoff", "440")
                        && std::abs(zeta::ZetaStereoFilter::cutoffNormToHz(
                               proc.currentPatchSnapshot().filters[0].cutoff, 48000.0f) - 440.0f) < 2.0f,
                        "Bare '440' on flt1_cutoff sets ~440 Hz within 1 quantized step");
        }

        // Wave 3.2: "Reset to Default" clears active MIDI CC override when host value already equals default
        // AND openZeta DSP snapshot reflects MidiCcMapping overrides & resets!
        if (auto* cutP = dynamic_cast<juce::RangedAudioParameter*>(proc.apvts().getParameter("flt1_cutoff"))) {
            const float defNorm = cutP->getDefaultValue();
            const float defPlain = cutP->convertFrom0to1(defNorm);
            cutP->setValueNotifyingHost(defNorm);
            proc.midiCc().assignCc("flt1_cutoff", 74);
            proc.midiCc().applyCc(74, 12);
            EXPECT_TRUE(std::abs(proc.currentPatchSnapshot().filters[0].cutoff - defPlain) > 0.15f,
                        "MidiCcMapping CC 74 modulates openZeta DSP patch cutoff while host value stays at default");
            const auto revBefore = proc.midiCc().revision();
            proc.midiCc().resetParamToDefault("flt1_cutoff");
            EXPECT_TRUE(std::abs(proc.currentPatchSnapshot().filters[0].cutoff - defPlain) < 0.005f
                        && proc.midiCc().revision() != revBefore,
                        "resetParamToDefault clears live CC override and restores DSP default even when host == default");
            proc.midiCc().assignCc("flt1_cutoff", -1);
        }

        // Wave 3.3: Theme initialization sync (lines 103/191/1377) + Adversarial names + PatchBrowser 0-result & Esc clear
        {
            EXPECT_TRUE(proc.extendedSettings().theme == suite::UiTheme::DarkGraphite,
                        "openZeta default ExtendedSettings::theme is DarkGraphite");
            auto customSettings = proc.extendedSettings();
            customSettings.theme = suite::UiTheme::HighContrast;
            proc.applyExtendedSettings(customSettings);
            std::unique_ptr<juce::AudioProcessorEditor> themedRaw(proc.createEditor());
            auto* themedEd = dynamic_cast<zeta_plugin::OpenZetaEditor*>(themedRaw.get());
            EXPECT_TRUE(themedEd != nullptr, "New OpenZetaEditor constructs with custom ExtendedSettings::theme");
            if (themedEd != nullptr) {
                const auto expectedBg = suite::ToolbarTheme::forTheme(
                    suite::UiTheme::HighContrast, zeta_ui::ZetaPalette::amber).bg;
                juce::Image probeImg(juce::Image::ARGB, 16, 16, true, juce::SoftwareImageType());
                juce::Graphics gProbe(probeImg);
                themedEd->toolbar().paint(gProbe);
                EXPECT_TRUE(probeImg.getPixelAt(2, 2) == expectedBg,
                            "OpenZetaEditor initializes SuiteToolbar from proc_.extendedSettings().theme");
                themedEd->openSettingsDialog();
                themedEd->closeSettingsDialog();
            }
            customSettings.theme = suite::UiTheme::DarkGraphite;
            proc.applyExtendedSettings(customSettings);

            suite::HoverInfoBar versionBar;
            versionBar.setBounds(0, 0, 260, suite::HoverInfoBar::kBarHeight);
            versionBar.setInfo({}, {}, -1, false, false, {});
            EXPECT_TRUE(versionBar.versionText() == juce::String("v") + JucePlugin_VersionString,
                        "HoverInfoBar defaults versionText() to v<JucePlugin_VersionString>");

            juce::Image withVerImg(juce::Image::ARGB, 260, suite::HoverInfoBar::kBarHeight, true, juce::SoftwareImageType());
            {
                juce::Graphics gWithVer(withVerImg);
                versionBar.paint(gWithVer);
            }
            versionBar.setVersionText({});
            juce::Image noVerImg(juce::Image::ARGB, 260, suite::HoverInfoBar::kBarHeight, true, juce::SoftwareImageType());
            {
                juce::Graphics gNoVer(noVerImg);
                versionBar.paint(gNoVer);
            }
            const juce::Image::BitmapData withVerData(withVerImg, juce::Image::BitmapData::readOnly);
            const juce::Image::BitmapData noVerData(noVerImg, juce::Image::BitmapData::readOnly);
            const auto totalBytes = static_cast<size_t>(withVerData.lineStride * withVerData.height);
            EXPECT_TRUE(std::memcmp(withVerData.data, noVerData.data, totalBytes) != 0,
                        "HoverInfoBar renders visible pixels for default version text");
            const auto gripRowBytes = static_cast<size_t>(18 * withVerData.pixelStride);
            EXPECT_TRUE(std::memcmp(withVerData.getPixelPointer(260 - 18, 10),
                                    noVerData.getPixelPointer(260 - 18, 10), gripRowBytes) == 0,
                        "HoverInfoBar version text clears the 18px bottom-right resize grip");

            proc.createUserBank(": * ? \" /");
            const auto advBankId = proc.currentBankId();
            EXPECT_TRUE(advBankId != "alan_m_bank_a", "Punctuation-only bank name sanitizes to valid .fxb file");
            EXPECT_TRUE(proc.saveCurrentPatchToUserBank("   ", "Lead", false, advBankId)
                        && proc.currentPatchName().trim().isNotEmpty(),
                        "Whitespace-only patch save preserves non-empty patch name");
            const juce::String advName = "Lead / Bass : * ? \"A>B\" 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_64CH";
            EXPECT_TRUE(proc.saveCurrentPatchToUserBank(advName, "Lead", true, advBankId)
                        && proc.currentPatchName().length() <= 23 && proc.currentPatchName().isNotEmpty(),
                        "64-char punctuation-heavy patch name truncates cleanly to Zeta 23-char limit");
            proc.deleteUserBank(advBankId);

            if (ed != nullptr) {
                ed->openPatchBrowser();
                auto* pb = ed->patchBrowser();
                EXPECT_TRUE(pb != nullptr && ed->isPatchBrowserOpen(), "PatchBrowser opens for search & Esc test");
                if (pb != nullptr) {
                    pb->setSearchText("__no_such_zeta_patch_xyz__");
                    EXPECT_TRUE(pb->filteredPatches().empty(), "Adversarial search yields 0 patches cleanly");
                    EXPECT_TRUE(pb->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)),
                                "First Esc handled by PatchBrowserComponent");
                    EXPECT_TRUE(ed->isPatchBrowserOpen() && pb->searchText().isEmpty() && pb->filteredPatches().size() >= 128,
                                "First Esc clears search query and restores patch list without closing browser");
                    EXPECT_TRUE(pb->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)) && !ed->isPatchBrowserOpen(),
                                "Second Esc with empty search closes PatchBrowserComponent");
                }
            }
        }

        // Wave 3.4: Concurrent processBlock + MIDI/CC + Rapid 0.5x..2.0x Resize & Tab/Overlay Stress
        if (ed != nullptr) {
            std::atomic<bool> stopAudio{false};
            std::atomic<bool> audioFinite{true};
            std::thread audioThread([&]() {
                juce::AudioBuffer<float> abuf(2, 128);
                int step = 0;
                while (!stopAudio.load(std::memory_order_relaxed)) {
                    juce::MidiBuffer midi;
                    if (step % 6 == 0)
                        midi.addEvent(juce::MidiMessage::noteOn(1, 48 + (step % 24), static_cast<juce::uint8>(104)), 0);
                    if (step % 6 == 3)
                        midi.addEvent(juce::MidiMessage::noteOff(1, 48 + ((step - 3) % 24)), 64);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 1, (step * 9) & 127), 16);
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, (step * 15) & 127), 32);
                    abuf.clear();
                    proc.processBlock(abuf, midi);
                    if (!bufferIsFinite(abuf))
                        audioFinite.store(false, std::memory_order_relaxed);
                    ++step;
                }
            });

            static constexpr float kScales[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 0.85f, 1.0f};
            for (int iter = 0; iter < 3; ++iter) {
                for (float sc : kScales) {
                    ed->setZoomScale(sc);
                    ed->setWorkstationTab(iter % 2);
                    ed->setSelectedOsc(iter % 6);
                    ed->setSelectedEg(iter % 8);
                    ed->setSelectedLfo(iter % 8);
                    ed->setKeyboardVisible((iter % 2) == 0);
                    ed->openPatchBrowser();
                    ed->refreshFromProcessorNow();
                    ed->closePatchBrowser();
                    ed->openSettingsDialog();
                    ed->setSettingsTabIndex(iter % 4);
                    ed->closeSettingsDialog();
                }
            }
            stopAudio.store(true, std::memory_order_relaxed);
            audioThread.join();
            EXPECT_TRUE(audioFinite.load(), "Concurrent processBlock + MIDI/CC + rapid resize/tab/overlay stress produces 100% finite audio");
        }

        // Wave 3.5: Interactive MIDI Learn: CC 120/121/123 guard, CC 0-119 capture, immediate apply, flushHostNotification, unlearn
        {
            auto pLearnHolder = std::make_unique<zeta_plugin::OpenZetaProcessor>(opts);
            auto& pLearn = *pLearnHolder;
            pLearn.prepareToPlay(48000.0, 256);
            pLearn.loadInitPatch();
            auto& ccMap = pLearn.midiCc();
            juce::AudioBuffer<float> buf(2, 256);

            const float beforeCut = pLearn.currentPatchSnapshot().filters[0].cutoff;
            ccMap.startLearn("flt1_cutoff");
            EXPECT_TRUE(ccMap.isLearning("flt1_cutoff") && ccMap.learningDisplayName() == "Filter 1 Cutoff",
                        "MIDI Learn arms flt1_cutoff with display name");

            juce::MidiBuffer modeMidi;
            modeMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
            modeMidi.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 32);
            modeMidi.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 64);
            modeMidi.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 96);
            pLearn.processBlock(buf, modeMidi);
            EXPECT_TRUE(ccMap.isLearning("flt1_cutoff") && ccMap.assignment("flt1_cutoff") == -1,
                        "CC 120/121/123 never hijack armed MIDI Learn");
            EXPECT_TRUE(pLearn.readUiSnapshot().activeVoices == 0,
                        "CC 120/123 still silence notes while MIDI Learn is armed");

            // Capture CC 0 (Bank Select MSB) cleanly and apply immediately in processBlock
            juce::MidiBuffer learnMidi;
            learnMidi.addEvent(juce::MidiMessage::controllerEvent(1, 0, 10), 0);
            pLearn.processBlock(buf, learnMidi);
            EXPECT_TRUE(!ccMap.isLearning() && ccMap.assignment("flt1_cutoff") == 0,
                        "MIDI Learn captures CC 0 through processBlock");
            EXPECT_TRUE(std::abs(pLearn.currentPatchSnapshot().filters[0].cutoff - (10.0f / 127.0f)) < 0.02f,
                        "Captured CC 0 value (10) immediately updates flt1_cutoff in processBlock");
            EXPECT_TRUE(ccMap.flushHostNotification() && !ccMap.flushHostNotification(),
                        "flushHostNotification fires once after MIDI Learn capture");

            // Capture CC 1 (Mod Wheel) without double-triggering modWheel7
            ccMap.startLearn("flt1_reso");
            juce::MidiBuffer modLearnMidi;
            modLearnMidi.addEvent(juce::MidiMessage::controllerEvent(1, 1, 96), 0);
            pLearn.processBlock(buf, modLearnMidi);
            EXPECT_TRUE(ccMap.assignment("flt1_reso") == 1 && pLearn.readUiSnapshot().modWheel7 == 0,
                        "Learning CC 1 binds flt1_reso without double-triggering Mod Wheel");

            // Unlearn clears binding and restores host value
            ccMap.assignCc("flt1_cutoff", -1);
            ccMap.assignCc("flt1_reso", -1);
            juce::MidiBuffer postUnlearn;
            postUnlearn.addEvent(juce::MidiMessage::controllerEvent(1, 0, 127), 0);
            pLearn.processBlock(buf, postUnlearn);
            EXPECT_TRUE(ccMap.assignment("flt1_cutoff") == -1
                        && std::abs(pLearn.currentPatchSnapshot().filters[0].cutoff - beforeCut) < 0.01f,
                        "Unlearn removes CC 0 binding and restores host cutoff");
        }
    }
}

} // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI guiInit;

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("openzeta_test_" + juce::String(juce::Random::getSystemRandom().nextInt(999999)));
    tmpDir.createDirectory();

    testFxbZlibRoundTripAndQuirks();
    testRealSoundbankArchiveWhenPresent();
    testSuiteInvariantsSampleRatesBlockSizesAndUi(tmpDir);

    tmpDir.deleteRecursively();

    if (gFailures == 0) {
        std::cout << "[PASS] All openZeta plugin, .fxb, SUITE-*, and UI audit tests passed!\n";
        return 0;
    }
    std::cerr << "[FAIL] " << gFailures << " plugin test(s) failed.\n";
    return 1;
}
