// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginEditor.h"
#include "plugin/PluginProcessor.h"
#include "preset/ZetaFxb.h"

#include <juce_events/juce_events.h>
#include <cmath>
#include <cstring>
#include <iostream>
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

    zeta_plugin::OpenZetaProcessor proc(opts);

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

    zeta_plugin::OpenZetaProcessor proc2(opts);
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

        zeta_plugin::OpenZetaProcessor pScale(opts);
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
