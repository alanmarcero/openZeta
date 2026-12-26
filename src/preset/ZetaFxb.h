// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaTypes.h"
#include <juce_core/juce_core.h>
#include <array>
#include <string>
#include <vector>

namespace zeta {

struct ZetaParsedRecordInfo {
    ZetaPatch patch;
    std::string wavetableSetBasename;
    std::array<std::string, 6> userWavNames{};
    std::string arpMidiFile; // Strictly terminated at first '\0'
    int32_t engineVersion = kFxbEngineVer;
};

class ZetaFxb final {
public:
    // Parse a single 4,996-byte little-endian program struct
    static bool parseProgramStruct4996(const uint8_t* bytes,
                                       size_t len,
                                       ZetaParsedRecordInfo& outInfo,
                                       juce::String& outError);

    // Serialize a ZetaPatch into an exact 4,996-byte little-endian program struct
    static void writeProgramStruct4996(const ZetaPatch& patch,
                                       uint8_t* outBytes4996) noexcept;

    // Load a 'z3ta' .fxb (FBCh, up to 768 programs) or .fxp (FPCh, 1 program) from raw bytes
    static bool loadFromMemory(const void* data,
                               size_t sizeBytes,
                               std::vector<ZetaPatch>& outPatches,
                               juce::String& outError,
                               std::vector<ZetaParsedRecordInfo>* outDetailed = nullptr);

    // Load .fxb, .fxp, or .zip containing .fxb/.fxp from disk
    static bool loadFromFile(const juce::File& file,
                             std::vector<ZetaPatch>& outPatches,
                             juce::String& outError);

    // Save 768-slot 'z3ta' zlib-compressed FBCh .fxb bank (pads <768 with '---' empty slots)
    static bool saveBankFxb(const std::vector<ZetaPatch>& patches,
                            juce::MemoryBlock& outData,
                            juce::String& outError);

    // Save single 1-slot 'z3ta' zlib-compressed FPCh .fxp preset
    static bool saveSingleFxp(const ZetaPatch& patch,
                              juce::MemoryBlock& outData,
                              juce::String& outError);

    // Generates the 128-patch 'Alan M Bank A' clean-room startup bank (+640 '---' slots when saved as 768-slot .fxb)
    static std::vector<ZetaPatch> buildAlanMBankA();
};

} // namespace zeta
