// SPDX-License-Identifier: MPL-2.0
#include "preset/ZetaFxb.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace zeta {

namespace {

uint32_t readU32BE(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24)
         | (static_cast<uint32_t>(p[1]) << 16)
         | (static_cast<uint32_t>(p[2]) << 8)
         |  static_cast<uint32_t>(p[3]);
}

int32_t readI32LE(const uint8_t* p) noexcept {
    const uint32_t u = static_cast<uint32_t>(p[0])
                     | (static_cast<uint32_t>(p[1]) << 8)
                     | (static_cast<uint32_t>(p[2]) << 16)
                     | (static_cast<uint32_t>(p[3]) << 24);
    return static_cast<int32_t>(u);
}

float readF32LE(const uint8_t* p) noexcept {
    const uint32_t u = static_cast<uint32_t>(p[0])
                     | (static_cast<uint32_t>(p[1]) << 8)
                     | (static_cast<uint32_t>(p[2]) << 16)
                     | (static_cast<uint32_t>(p[3]) << 24);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(float));
    return f;
}

void writeU32BE(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

void writeI32LE(uint8_t* p, int32_t v) noexcept {
    const auto u = static_cast<uint32_t>(v);
    p[0] = static_cast<uint8_t>(u & 0xFFu);
    p[1] = static_cast<uint8_t>((u >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((u >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((u >> 24) & 0xFFu);
}

void writeF32LE(uint8_t* p, float f) noexcept {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(uint32_t));
    p[0] = static_cast<uint8_t>(u & 0xFFu);
    p[1] = static_cast<uint8_t>((u >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((u >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((u >> 24) & 0xFFu);
}

// Reads NUL-terminated ASCII string up to maxCap, stopping strictly at first '\0'
std::string readNulTerminated(const uint8_t* p, size_t maxCap) {
    size_t len = 0;
    while (len < maxCap && p[len] != 0)
        ++len;
    return std::string(reinterpret_cast<const char*>(p), len);
}

// Strips Windows ('\') and POSIX ('/') path prefixes to basename
std::string stripPathPrefix(const std::string& rawPath) {
    const auto posBack = rawPath.find_last_of('\\');
    const auto posFwd  = rawPath.find_last_of('/');
    size_t start = 0;
    if (posBack != std::string::npos)
        start = std::max(start, posBack + 1);
    if (posFwd != std::string::npos)
        start = std::max(start, posFwd + 1);
    return rawPath.substr(start);
}

bool decompressZlibPayload(const uint8_t* compBytes,
                           size_t compLen,
                           juce::MemoryBlock& outRaw,
                           juce::String& outError) {
    if (compBytes == nullptr || compLen < 2) {
        outError = "Compressed chunk payload is too small";
        return false;
    }

    juce::MemoryInputStream memIn(compBytes, compLen, false);
    juce::GZIPDecompressorInputStream zlibIn(&memIn, false, juce::GZIPDecompressorInputStream::zlibFormat);

    outRaw.reset();
    uint8_t chunk[32768];
    while (!zlibIn.isExhausted()) {
        const int n = zlibIn.read(chunk, static_cast<int>(sizeof(chunk)));
        if (n <= 0)
            break;
        outRaw.append(chunk, static_cast<size_t>(n));
        if (outRaw.getSize() > 16 * 1024 * 1024) {
            outError = "Decompressed preset chunk exceeds safety limit";
            return false;
        }
    }

    if (outRaw.getSize() < static_cast<size_t>(kFxbStructBytes)) {
        outError = "Failed to decompress zlib preset payload";
        return false;
    }
    return true;
}

bool compressZlibPayload(const void* rawBytes,
                         size_t rawLen,
                         juce::MemoryBlock& outComp,
                         juce::String& outError) {
    outComp.reset();
    {
        juce::MemoryOutputStream memOut(outComp, false);
        // windowBits = 0 selects zlib MAX_WBITS (15) -> standard RFC 1950 zlib stream (0x78 0x9C)
        juce::GZIPCompressorOutputStream zlibOut(memOut, 6, 0);
        if (!zlibOut.write(rawBytes, rawLen)) {
            outError = "Failed to write zlib stream";
            return false;
        }
        zlibOut.flush();
    }
    if (outComp.getSize() < 2) {
        outError = "Empty zlib output stream";
        return false;
    }
    return true;
}

} // namespace

bool ZetaFxb::parseProgramStruct4996(const uint8_t* bytes,
                                     size_t len,
                                     ZetaParsedRecordInfo& outInfo,
                                     juce::String& outError) {
    if (bytes == nullptr || len < static_cast<size_t>(kFxbStructBytes)) {
        outError = "Program struct shorter than 4996 bytes";
        return false;
    }

    const int32_t ver = readI32LE(bytes + 0x1380);
    if (ver != kFxbEngineVer && ver != 14000 && ver != 20000 && ver != 21000) {
        outError = "Unexpected binary program version stamp: " + juce::String(ver);
        return false;
    }
    outInfo.engineVersion = ver;

    std::array<float, kFxbNumFloats> floats{};
    for (int i = 0; i < kFxbNumFloats; ++i)
        floats[static_cast<size_t>(i)] = readF32LE(bytes + static_cast<size_t>(i) * 4u);

    // 0x0930..0x0947 (24 B): Patch Name
    const std::string nameStr = readNulTerminated(bytes + 0x0930, 24);
    char nameBuf[24]{};
    std::strncpy(nameBuf, nameStr.c_str(), sizeof(nameBuf) - 1);

    // 0x0948..0x0A4B (260 B): Wavetable Set Path -> strip Windows path prefix
    outInfo.wavetableSetBasename = stripPathPrefix(readNulTerminated(bytes + 0x0948, 260));

    // 0x0A4C..0x1063 (6 x 260 B): User PCM Wave Paths 1..6
    for (size_t u = 0; u < 6; ++u)
        outInfo.userWavNames[u] = stripPathPrefix(readNulTerminated(bytes + 0x0A4C + u * 260u, 260));

    // 0x1064..0x1167 (260 B): Arp MIDI path (MUST stop at first '\0' to ignore trailing Win32 heap bytes!)
    outInfo.arpMidiFile = stripPathPrefix(readNulTerminated(bytes + 0x1064, 260));

    outInfo.patch = ZetaPatch::fromFxbFloats(floats.data(), nameBuf);
    return true;
}

void ZetaFxb::writeProgramStruct4996(const ZetaPatch& patch, uint8_t* outBytes) noexcept {
    if (outBytes == nullptr)
        return;

    std::memset(outBytes, 0, static_cast<size_t>(kFxbStructBytes));

    std::array<float, kFxbNumFloats> floats{};
    patch.toFxbFloats(floats.data());
    for (int i = 0; i < kFxbNumFloats; ++i)
        writeF32LE(outBytes + static_cast<size_t>(i) * 4u, floats[static_cast<size_t>(i)]);

    // 0x0930: char name[24]
    std::strncpy(reinterpret_cast<char*>(outBytes + 0x0930), patch.name, 23);

    // 0x0948: default wavetable set filename token
    static constexpr char kOscSet[] = {'o','s','c','i','l','l','.','s','e','t','\0'};
    std::memcpy(outBytes + 0x0948, kOscSet, sizeof(kOscSet));

    // 0x0A4C: user1.wav .. user6.wav
    for (int u = 0; u < 6; ++u) {
        char uName[16]{};
        std::snprintf(uName, sizeof(uName), "user%d.wav", u + 1);
        std::memcpy(outBytes + 0x0A4C + static_cast<size_t>(u) * 260u, uName, std::strlen(uName) + 1);
    }

    // 0x1064: arp_midi_file = "" (cleanly zeroed)
    // 0x1380: int32 LE version = 15000
    writeI32LE(outBytes + 0x1380, kFxbEngineVer);
}

bool ZetaFxb::loadFromMemory(const void* data,
                             size_t sizeBytes,
                             std::vector<ZetaPatch>& outPatches,
                             juce::String& outError,
                             std::vector<ZetaParsedRecordInfo>* outDetailed) {
    outPatches.clear();
    if (outDetailed != nullptr)
        outDetailed->clear();

    if (data == nullptr || sizeBytes < 60) {
        outError = "Preset file is too small";
        return false;
    }

    const auto* b = static_cast<const uint8_t*>(data);
    const uint32_t chunkMagic = readU32BE(b + 0x00);
    // Note: byteSize at 0x04 is tolerated even when 0 (common host export quirk)!
    const uint32_t fxMagic    = readU32BE(b + 0x08);
    const uint32_t fxId       = readU32BE(b + 0x10);

    if (chunkMagic != kFxbChunkMagic) {
        outError = "Missing VST2 CcnK header magic";
        return false;
    }
    if (fxId != kFxbZetaFxId) {
        outError = "Unsupported preset fxID (expected Zeta chunk)";
        return false;
    }

    size_t chunkOffset = 0;
    uint32_t chunkSize = 0;
    uint32_t expectedProgs = 1;

    if (fxMagic == kFxbBankMagic) {
        if (sizeBytes < 160) {
            outError = "FBCh bank header truncated";
            return false;
        }
        expectedProgs = readU32BE(b + 0x18);
        chunkSize     = readU32BE(b + 0x9C);
        chunkOffset   = 0xA0; // 160
    } else if (fxMagic == kFxbProgMagic) {
        if (sizeBytes < 60) {
            outError = "FPCh preset header truncated";
            return false;
        }
        expectedProgs = 1;
        chunkSize     = readU32BE(b + 0x38);
        chunkOffset   = 0x3C; // 60
    } else {
        outError = "Unsupported fxMagic (expected FBCh or FPCh)";
        return false;
    }

    if (chunkOffset >= sizeBytes) {
        outError = "Preset chunk payload missing";
        return false;
    }
    const size_t availPayload = sizeBytes - chunkOffset;
    const size_t payloadLen = (chunkSize > 0 && chunkSize <= availPayload) ? static_cast<size_t>(chunkSize) : availPayload;

    juce::MemoryBlock decompressed;
    if (!decompressZlibPayload(b + chunkOffset, payloadLen, decompressed, outError))
        return false;

    if (decompressed.getSize() % static_cast<size_t>(kFxbStructBytes) != 0) {
        outError = "Decompressed size (" + juce::String(decompressed.getSize()) + ") is not a multiple of 4996 bytes";
        return false;
    }

    const size_t count = decompressed.getSize() / static_cast<size_t>(kFxbStructBytes);
    if (expectedProgs > 0 && count == 0) {
        outError = "Bank contained zero programs";
        return false;
    }

    const auto* rawStructs = static_cast<const uint8_t*>(decompressed.getData());
    outPatches.reserve(count);
    if (outDetailed != nullptr)
        outDetailed->reserve(count);

    for (size_t i = 0; i < count; ++i) {
        ZetaParsedRecordInfo info;
        if (!parseProgramStruct4996(rawStructs + i * static_cast<size_t>(kFxbStructBytes),
                                    static_cast<size_t>(kFxbStructBytes), info, outError)) {
            return false;
        }
        outPatches.push_back(info.patch);
        if (outDetailed != nullptr)
            outDetailed->push_back(std::move(info));
    }

    return true;
}

bool ZetaFxb::loadFromFile(const juce::File& file,
                           std::vector<ZetaPatch>& outPatches,
                           juce::String& outError) {
    if (!file.existsAsFile()) {
        outError = "File does not exist: " + file.getFullPathName();
        return false;
    }

    if (file.hasFileExtension(".zip")) {
        juce::ZipFile zip(file);
        for (int i = 0; i < zip.getNumEntries(); ++i) {
            const auto* entry = zip.getEntry(i);
            if (entry == nullptr)
                continue;
            const juce::String fn = entry->filename.toLowerCase();
            if (fn.endsWith(".fxb") || fn.endsWith(".fxp")) {
                std::unique_ptr<juce::InputStream> is(zip.createStreamForEntry(i));
                if (is == nullptr)
                    continue;
                juce::MemoryBlock mb;
                is->readIntoMemoryBlock(mb);
                if (loadFromMemory(mb.getData(), mb.getSize(), outPatches, outError))
                    return true;
            }
        }
        if (outError.isEmpty())
            outError = "No valid Zeta .fxb or .fxp found in zip archive";
        return false;
    }

    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb)) {
        outError = "Unable to read file: " + file.getFullPathName();
        return false;
    }
    return loadFromMemory(mb.getData(), mb.getSize(), outPatches, outError);
}

bool ZetaFxb::saveBankFxb(const std::vector<ZetaPatch>& patches,
                          juce::MemoryBlock& outData,
                          juce::String& outError) {
    // Always write canonical 768-program (6 banks A..F x 128) decompressed image = 3,836,928 bytes
    std::vector<uint8_t> raw(static_cast<size_t>(kFxbNumPrograms) * static_cast<size_t>(kFxbStructBytes), 0u);
    const ZetaPatch emptySlot = ZetaPatch::makeEmptySlot();

    for (int i = 0; i < kFxbNumPrograms; ++i) {
        const ZetaPatch& src = (static_cast<size_t>(i) < patches.size()) ? patches[static_cast<size_t>(i)] : emptySlot;
        writeProgramStruct4996(src, raw.data() + static_cast<size_t>(i) * static_cast<size_t>(kFxbStructBytes));
    }
    // Slot 0 bookmark convention
    const float activeCount = static_cast<float>(std::min<size_t>(patches.size(), kFxbNumPrograms));
    writeF32LE(raw.data() + 587u * 4u, activeCount);

    juce::MemoryBlock compressed;
    if (!compressZlibPayload(raw.data(), raw.size(), compressed, outError))
        return false;

    const auto chunkSize = static_cast<uint32_t>(compressed.getSize());
    outData.setSize(160u + chunkSize, true);
    auto* hdr = static_cast<uint8_t*>(outData.getData());

    writeU32BE(hdr + 0x00, kFxbChunkMagic);            // 'CcnK'
    writeU32BE(hdr + 0x04, 152u + chunkSize);          // byteSize
    writeU32BE(hdr + 0x08, kFxbBankMagic);             // 'FBCh'
    writeU32BE(hdr + 0x0C, 1u);                        // version = 1
    writeU32BE(hdr + 0x10, kFxbZetaFxId);              // 'z3ta'
    writeU32BE(hdr + 0x14, 1u);                        // fxVersion = 1
    writeU32BE(hdr + 0x18, static_cast<uint32_t>(kFxbNumPrograms)); // 768
    writeU32BE(hdr + 0x9C, chunkSize);
    std::memcpy(hdr + 0xA0, compressed.getData(), chunkSize);
    return true;
}

bool ZetaFxb::saveSingleFxp(const ZetaPatch& patch,
                            juce::MemoryBlock& outData,
                            juce::String& outError) {
    std::array<uint8_t, kFxbStructBytes> raw{};
    writeProgramStruct4996(patch, raw.data());

    juce::MemoryBlock compressed;
    if (!compressZlibPayload(raw.data(), raw.size(), compressed, outError))
        return false;

    const auto chunkSize = static_cast<uint32_t>(compressed.getSize());
    outData.setSize(60u + chunkSize, true);
    auto* hdr = static_cast<uint8_t*>(outData.getData());

    writeU32BE(hdr + 0x00, kFxbChunkMagic);   // 'CcnK'
    writeU32BE(hdr + 0x04, 52u + chunkSize);  // byteSize
    writeU32BE(hdr + 0x08, kFxbProgMagic);    // 'FPCh'
    writeU32BE(hdr + 0x0C, 1u);               // version = 1
    writeU32BE(hdr + 0x10, kFxbZetaFxId);     // 'z3ta'
    writeU32BE(hdr + 0x14, 1u);               // fxVersion = 1
    writeU32BE(hdr + 0x18, static_cast<uint32_t>(kFxbNumFloats));
    std::strncpy(reinterpret_cast<char*>(hdr + 0x1C), patch.name, 27);
    writeU32BE(hdr + 0x38, chunkSize);
    std::memcpy(hdr + 0x3C, compressed.getData(), chunkSize);
    return true;
}

// ============================================================================
// 128-Patch Clean-Room 'Alan M Bank A' Generator (Zero Brand Names!)
// ============================================================================

std::vector<ZetaPatch> ZetaFxb::buildAlanMBankA() {
    std::vector<ZetaPatch> bank;
    bank.reserve(kFxbBankSize);

    struct Recipe {
        const char* name;
        int cat; // 0=SupersawLead, 1=SyncFmLead, 2=ReeseBass, 3=PunchBass, 4=TrancePluck, 5=SpectralPad, 6=ArpSeq, 7=KeysBellFx
        int w1, w2, w3, w4;
        bool multi1, multi2;
        int flt1, flt2, routing;
        float cut1, res1, sep1, cut2, res2;
        int shaperIdx;
        float shaperAmt;
    };

    static constexpr Recipe kRecipes[128] = {
        // 001..020: Anthemic 48-Saw & Uplifting Leads
        {"LD Hyperion 48-Saw",     0,  1, 12,  9,  2, true,  true,  3, 4, 1, 0.78f, 0.22f, 0.00f, 0.14f, 0.10f,  0, 0.12f},
        {"LD Zenith Anthem",       0, 12,  1, 15,  9, true,  true,  2, 4, 1, 0.84f, 0.26f, 0.08f, 0.16f, 0.12f,  5, 0.18f},
        {"LD Astral Uplifter",     0,  1,  9, 10, 54, true,  true,  3, 4, 1, 0.80f, 0.30f, 0.14f, 0.12f, 0.08f, 10, 0.62f},
        {"LD Solar Flare Stack",   0,  9, 12,  1, 59, true,  true,  2, 4, 1, 0.86f, 0.18f, 0.00f, 0.18f, 0.15f,  4, 0.20f},
        {"LD Horizon Euphoria",    0,  1,  2, 12, 14, true,  true,  3, 0, 1, 0.82f, 0.24f, 0.06f, 0.50f, 0.00f,  0, 0.08f},
        {"LD Nebula SuperLead",    0, 10,  1, 12,  4, true,  true,  2, 4, 1, 0.76f, 0.32f, 0.18f, 0.15f, 0.10f, 10, 0.58f},
        {"LD Obsidian Trance",     0, 12,  9,  1,  7, true,  true,  3, 4, 1, 0.74f, 0.36f, 0.12f, 0.14f, 0.14f,  4, 0.28f},
        {"LD Prism Unison",        0,  1, 11, 12, 15, true,  true,  2, 0, 1, 0.88f, 0.20f, 0.00f, 0.50f, 0.00f,  1, 0.15f},
        {"LD Velocity Stadium",    0,  9,  1,  5, 12, true,  true,  3, 4, 1, 0.79f, 0.28f, 0.10f, 0.16f, 0.10f,  8, 0.16f},
        {"LD Champagne Hook",      0,  1, 12,  2, 43, true,  true,  2, 4, 1, 0.83f, 0.24f, 0.05f, 0.12f, 0.10f,  5, 0.22f},
        {"LD HardSync Screamer",   1,  1, 12,  1,  0, false, true,  2, 4, 1, 0.77f, 0.42f, 0.20f, 0.18f, 0.15f,  8, 0.42f},
        {"LD PhaseWarp Edge",      1, 12, 16,  9,  0, true,  false, 3, 4, 1, 0.72f, 0.38f, 0.25f, 0.15f, 0.10f,  0, 0.46f},
        {"LD Acid Sync Razor",     1, 56,  1, 17,  0, false, true,  3, 4, 1, 0.66f, 0.58f, 0.30f, 0.16f, 0.20f,  4, 0.35f},
        {"LD Cybernetic FM",       1, 23,  1, 19,  0, false, true,  2, 0, 1, 0.81f, 0.30f, 0.12f, 0.50f, 0.00f,  1, 0.28f},
        {"LD Fifths Anthem",       1, 52,  1, 12,  9, true,  true,  2, 4, 1, 0.82f, 0.25f, 0.00f, 0.14f, 0.10f,  5, 0.15f},
        {"LD Electro Bite",        1,  4,  1, 18, 58, true,  false, 3, 4, 1, 0.71f, 0.46f, 0.22f, 0.20f, 0.16f,  9, 0.24f},
        {"LD Vortex Mono Glide",   1,  1,  5, 12, 54, true,  true,  3, 0, 1, 0.75f, 0.34f, 0.15f, 0.50f, 0.00f, 10, 0.66f},
        {"LD Formant Talker",      1, 25,  1, 26,  0, true,  false, 9, 0, 1, 0.52f, 0.48f, 0.32f, 0.50f, 0.00f,  0, 0.22f},
        {"LD Midnight Express",    0,  2,  1, 11, 13, true,  true,  2, 4, 1, 0.76f, 0.28f, 0.08f, 0.12f, 0.08f, 10, 0.55f},
        {"LD Supernova Crest",     0,  1,  9, 12, 15, true,  true,  3, 4, 1, 0.85f, 0.22f, 0.04f, 0.15f, 0.12f,  0, 0.16f},

        // 021..044: Neuro / Reese Twin-Peak Separation Basses & Rolling Trance Basses
        {"BA Neuro Twin-Peak",     2,  1, 12, 54,  5, true,  true,  3, 7, 0, 0.44f, 0.62f, 0.48f, 0.58f, 0.54f,  0, 0.38f},
        {"BA Separation Reese",    2,  1,  2,  9, 53, true,  true,  3, 3, 1, 0.42f, 0.56f, 0.55f, 0.52f, 0.44f,  4, 0.32f},
        {"BA 72dB Sub Crusher",    2, 54,  1, 53,  4, true,  false, 3, 3, 1, 0.38f, 0.42f, 0.18f, 0.40f, 0.36f,  5, 0.40f},
        {"BA Neurofunk Morph",     2,  9,  1, 25, 54, true,  true,  3, 9, 0, 0.46f, 0.58f, 0.50f, 0.48f, 0.52f,  1, 0.34f},
        {"BA RingMod Growler",     2,  1,  4, 54,  0, false, true,  3, 4, 1, 0.48f, 0.52f, 0.36f, 0.08f, 0.18f,  4, 0.42f},
        {"BA Vowel Notch Bass",    2, 12, 26, 53,  1, true,  false, 3, 8, 1, 0.50f, 0.50f, 0.42f, 0.56f, 0.60f,  0, 0.30f},
        {"BA Warp Fold Sub",       2,  3,  1, 53,  0, false, true,  2, 0, 1, 0.40f, 0.46f, 0.22f, 0.50f, 0.00f,  0, 0.56f},
        {"BA Dark Matter Reese",   2,  1,  5, 11, 53, true,  true,  3, 5, 1, 0.43f, 0.54f, 0.46f, 0.09f, 0.22f, 10, 0.64f},
        {"BA Offbeat Trance",      3,  1, 54, 12,  0, false, false, 3, 0, 1, 0.34f, 0.38f, 0.00f, 0.50f, 0.00f,  4, 0.22f},
        {"BA Rolling 16th Saw",    3, 12,  1, 53,  0, false, false, 2, 0, 1, 0.36f, 0.34f, 0.00f, 0.50f, 0.00f,  5, 0.25f},
        {"BA Punchy Electro",      3,  4,  1, 55, 58, false, true,  3, 4, 1, 0.39f, 0.48f, 0.12f, 0.07f, 0.10f,  4, 0.30f},
        {"BA Acid 36dB Squelch",   3, 56, 57, 53,  0, false, false, 3, 0, 1, 0.32f, 0.76f, 0.24f, 0.50f, 0.00f, 10, 0.60f},
        {"BA FM Solid Knock",      3, 23, 53,  1,  0, false, false, 2, 0, 1, 0.45f, 0.28f, 0.00f, 0.50f, 0.00f,  5, 0.30f},
        {"BA Sub Octave Anchor",   3, 53, 54,  3,  0, false, false, 3, 0, 1, 0.29f, 0.22f, 0.00f, 0.50f, 0.00f,  5, 0.45f},
        {"BA BitCrush Grime",      3,  1, 34, 54,  0, true,  false, 2, 4, 1, 0.47f, 0.50f, 0.20f, 0.10f, 0.15f,  9, 0.36f},
        {"BA HardDriver Mid",      3,  9,  5, 54,  0, true,  true,  3, 4, 1, 0.44f, 0.44f, 0.28f, 0.11f, 0.18f,  4, 0.48f},
        {"BA Hollow Pulse Sub",    3,  7, 13, 53,  0, false, false, 2, 0, 1, 0.37f, 0.40f, 0.10f, 0.50f, 0.00f, 10, 0.70f},
        {"BA Prog House Deep",     3,  2, 53,  6,  0, false, false, 3, 0, 1, 0.33f, 0.30f, 0.05f, 0.50f, 0.00f,  5, 0.28f},
        {"BA Metallic Slap",       3, 21,  1, 54,  0, false, false, 2, 0, 1, 0.50f, 0.36f, 0.14f, 0.50f, 0.00f,  2, 0.25f},
        {"BA SelfSync Snarl",      2,  1, 12, 54,  0, false, true,  3, 4, 1, 0.46f, 0.56f, 0.35f, 0.10f, 0.15f,  8, 0.48f},
        {"BA Cyber Punk Split",    2, 10,  4, 54, 58, true,  true,  3, 7, 0, 0.41f, 0.52f, 0.40f, 0.62f, 0.48f,  6, 0.32f},
        {"BA Twin Formant Sub",    2, 28,  1, 53,  0, true,  false, 9, 3, 0, 0.55f, 0.54f, 0.38f, 0.30f, 0.24f,  0, 0.24f},
        {"BA Club Pressure",       3,  1,  4, 53,  0, true,  false, 3, 0, 1, 0.35f, 0.38f, 0.08f, 0.50f, 0.00f,  4, 0.26f},
        {"BA Midnight Stepper",    3, 12,  7, 54,  0, false, false, 2, 0, 1, 0.38f, 0.42f, 0.12f, 0.50f, 0.00f, 10, 0.58f},

        // 045..068: Crisp Trance Plucks & Progressive Chords
        {"PL Coastal Sun Pluck",   4,  1, 12,  2,  0, true,  true,  2, 4, 1, 0.36f, 0.24f, 0.06f, 0.12f, 0.08f, 10, 0.56f},
        {"PL Crystal MultiPluck",  4,  9,  1, 24,  0, true,  true,  2, 4, 1, 0.40f, 0.28f, 0.10f, 0.14f, 0.10f,  5, 0.15f},
        {"PL Velvet Chord Stab",   4,  1,  2,  5, 11, true,  true,  3, 4, 1, 0.34f, 0.26f, 0.08f, 0.10f, 0.06f,  0, 0.10f},
        {"PL Glass Bell Pluck",    4, 19,  1, 24,  0, false, true,  2, 0, 1, 0.48f, 0.22f, 0.04f, 0.50f, 0.00f,  3, 0.22f},
        {"PL Horizon Sunset",      4,  2, 12,  6, 58, true,  true,  2, 4, 1, 0.38f, 0.20f, 0.00f, 0.12f, 0.08f, 10, 0.54f},
        {"PL Symmetric Pulse",     4,  4,  7,  1,  0, true,  false, 2, 0, 1, 0.42f, 0.32f, 0.12f, 0.50f, 0.00f, 10, 0.72f},
        {"PL Harmonic Harp",       4, 35,  6, 24,  0, false, true,  1, 4, 1, 0.46f, 0.18f, 0.00f, 0.14f, 0.08f,  3, 0.30f},
        {"PL Progressive Fifths",  4, 52,  1,  2,  0, true,  true,  2, 4, 1, 0.37f, 0.25f, 0.08f, 0.12f, 0.08f,  5, 0.18f},
        {"PL Tech Short Drop",     4, 12,  4, 59,  0, true,  false, 3, 4, 1, 0.32f, 0.44f, 0.18f, 0.15f, 0.12f,  4, 0.24f},
        {"PL Amber Marimba",       4, 22,  3,  6,  0, false, false, 2, 0, 1, 0.44f, 0.16f, 0.00f, 0.50f, 0.00f,  5, 0.35f},
        {"PL Starlight Pick",      4,  1, 20, 12,  0, true,  false, 2, 4, 1, 0.41f, 0.26f, 0.10f, 0.14f, 0.10f,  7, 0.20f},
        {"PL TwinPeak Koto",       4, 49,  1, 30,  0, false, true,  3, 6, 0, 0.43f, 0.38f, 0.30f, 0.64f, 0.35f,  2, 0.26f},
        {"PL Deep House Chord",    4,  2,  5, 37,  0, true,  false, 2, 4, 1, 0.33f, 0.28f, 0.10f, 0.10f, 0.08f, 13, 0.25f},
        {"PL Aurora Borealis",     4,  9, 11,  1, 24, true,  true,  2, 4, 1, 0.39f, 0.24f, 0.06f, 0.13f, 0.08f,  0, 0.14f},
        {"PL Silicon Pizzicato",   4, 14,  8, 58,  0, true,  false, 3, 0, 1, 0.35f, 0.30f, 0.12f, 0.50f, 0.00f,  7, 0.28f},
        {"PL Resonance Snap",      4, 31,  1, 12,  0, true,  false, 3, 0, 1, 0.34f, 0.58f, 0.22f, 0.50f, 0.00f,  4, 0.20f},
        {"PL Neon Clavinet",       4, 48,  7,  1,  0, false, false, 2, 4, 1, 0.52f, 0.34f, 0.14f, 0.18f, 0.14f, 10, 0.65f},
        {"PL Dreamscape Drop",     4,  1,  2, 45,  0, true,  true,  2, 4, 1, 0.38f, 0.22f, 0.08f, 0.12f, 0.08f,  3, 0.18f},
        {"PL Comb Plucked Wire",   4, 12, 32, 58,  0, false, false, 10, 1, 1, 0.54f, 0.64f, 0.20f, 0.68f, 0.15f,  0, 0.12f},
        {"PL Morphing Mallet",     4, 20,  6, 50,  0, false, true,  2, 0, 1, 0.47f, 0.20f, 0.05f, 0.50f, 0.00f,  1, 0.18f},
        {"PL Uplifting Riff",      4,  1,  9, 12,  2, true,  true,  2, 4, 1, 0.43f, 0.28f, 0.08f, 0.14f, 0.10f,  0, 0.10f},
        {"PL Echo Chamber",        4, 11,  4, 24,  0, true,  false, 2, 4, 1, 0.40f, 0.30f, 0.12f, 0.15f, 0.10f, 10, 0.60f},
        {"PL Festival Pluck",      4,  1, 12, 15,  9, true,  true,  3, 4, 1, 0.42f, 0.26f, 0.06f, 0.13f, 0.08f,  4, 0.16f},
        {"PL Lucid Horizon",       4,  2,  6, 24,  1, true,  true,  2, 0, 1, 0.39f, 0.22f, 0.04f, 0.50f, 0.00f,  5, 0.20f},

        // 069..092: Lush Spectral Waveshaped Pads & Choirs
        {"PD Celestial 48-Pad",    5,  1,  2, 44, 45, true,  true,  2, 4, 1, 0.58f, 0.20f, 0.12f, 0.14f, 0.08f, 10, 0.56f},
        {"PD Cathedral Formants",  5, 45, 46, 25,  2, true,  true,  9, 1, 0, 0.54f, 0.36f, 0.24f, 0.62f, 0.18f,  0, 0.18f},
        {"PD Velvet Analog Silk",  5,  1,  2, 11,  6, true,  true,  3, 4, 1, 0.52f, 0.24f, 0.10f, 0.12f, 0.06f, 13, 0.22f},
        {"PD Spectral Shimmer",    5, 24, 44,  9, 50, true,  true,  1, 5, 0, 0.66f, 0.22f, 0.16f, 0.42f, 0.24f,  0, 0.28f},
        {"PD Deep Space Drift",    5,  2, 28, 44, 58, true,  true,  3, 4, 1, 0.48f, 0.32f, 0.28f, 0.10f, 0.10f,  1, 0.24f},
        {"PD Angelic Vox Sweep",   5, 45, 27, 46,  1, true,  true,  2, 9, 0, 0.60f, 0.26f, 0.18f, 0.50f, 0.40f,  5, 0.16f},
        {"PD Warm Ensemble",       5, 44,  1,  2, 43, true,  true,  2, 4, 1, 0.56f, 0.18f, 0.06f, 0.12f, 0.08f, 10, 0.54f},
        {"PD Glass Glacier",       5, 24, 19, 40,  6, true,  false, 2, 4, 1, 0.68f, 0.24f, 0.14f, 0.18f, 0.12f,  3, 0.32f},
        {"PD Twin-Peak Nebula",    5,  1,  9, 44, 29, true,  true,  3, 7, 0, 0.50f, 0.46f, 0.42f, 0.58f, 0.40f,  0, 0.22f},
        {"PD Golden Dusk",         5,  2, 11, 36,  6, true,  true,  2, 0, 1, 0.54f, 0.20f, 0.08f, 0.50f, 0.00f, 13, 0.20f},
        {"PD Cryogenic Halo",      5, 35, 24, 45, 51, true,  true,  1, 4, 1, 0.64f, 0.28f, 0.15f, 0.16f, 0.12f, 12, 0.26f},
        {"PD Solaris Strings",     5, 44, 12,  1, 14, true,  true,  2, 4, 1, 0.62f, 0.22f, 0.10f, 0.14f, 0.10f, 10, 0.58f},
        {"PD Subterranean Swell",  5, 54,  2, 28, 44, true,  true,  3, 0, 1, 0.44f, 0.34f, 0.22f, 0.50f, 0.00f,  0, 0.20f},
        {"PD Phasor Horizon",      5,  1, 13, 44,  7, true,  true,  2, 8, 1, 0.60f, 0.30f, 0.20f, 0.52f, 0.48f, 10, 0.64f},
        {"PD Ethereal Fifths",     5, 52, 44, 24,  2, true,  true,  2, 4, 1, 0.59f, 0.22f, 0.12f, 0.14f, 0.08f,  5, 0.18f},
        {"PD Harmonic Ocean",      5,  9, 10, 45,  2, true,  true,  3, 4, 1, 0.53f, 0.28f, 0.18f, 0.12f, 0.10f,  2, 0.22f},
        {"PD Vintage Tape Pad",    5,  1,  5, 44,  6, true,  true,  2, 0, 1, 0.49f, 0.20f, 0.08f, 0.50f, 0.00f, 13, 0.30f},
        {"PD Starlight Choir",     5, 46, 45, 24,  1, true,  true,  2, 4, 1, 0.61f, 0.24f, 0.14f, 0.16f, 0.10f,  0, 0.14f},
        {"PD Prism Atmosphere",    5, 33, 24, 44, 58, true,  true,  2, 6, 0, 0.57f, 0.30f, 0.24f, 0.64f, 0.32f,  6, 0.24f},
        {"PD Endless Trance Pad",  5,  1, 12, 44,  2, true,  true,  3, 4, 1, 0.56f, 0.24f, 0.10f, 0.14f, 0.08f, 10, 0.55f},
        {"PD Lunar Eclipse",       5, 29,  2, 47, 53, true,  true,  3, 9, 0, 0.46f, 0.38f, 0.32f, 0.44f, 0.38f,  1, 0.20f},
        {"PD Radiant Dawn",        5, 11, 24, 44,  9, true,  true,  2, 4, 1, 0.65f, 0.20f, 0.08f, 0.15f, 0.08f,  3, 0.20f},
        {"PD Emerald Canopy",      5, 40, 44,  2,  6, true,  true,  2, 4, 1, 0.55f, 0.22f, 0.10f, 0.12f, 0.08f,  5, 0.22f},
        {"PD Zenith Symphony",     5, 44, 43,  1, 45, true,  true,  2, 4, 1, 0.60f, 0.22f, 0.12f, 0.13f, 0.08f, 10, 0.56f},

        // 093..112: Tempo-Synced Arpeggios & Rhythmic Sequences
        {"AR Cyber Gate 16th",     6,  1, 12,  4,  0, true,  true,  2, 4, 1, 0.44f, 0.34f, 0.12f, 0.14f, 0.10f, 10, 0.58f},
        {"AR Uplifting Runner",    6,  9,  1, 12,  2, true,  true,  2, 4, 1, 0.48f, 0.28f, 0.08f, 0.15f, 0.10f,  0, 0.15f},
        {"AR Acid Sequencer",      6, 56,  1, 57,  0, false, true,  3, 0, 1, 0.38f, 0.66f, 0.26f, 0.50f, 0.00f,  4, 0.28f},
        {"AR Crystal Cascade",     6, 19, 24,  1,  0, false, true,  2, 4, 1, 0.56f, 0.24f, 0.10f, 0.16f, 0.08f,  3, 0.24f},
        {"AR Nightrider Pulse",    6,  4,  7, 54,  0, true,  false, 3, 4, 1, 0.42f, 0.40f, 0.16f, 0.10f, 0.12f, 10, 0.68f},
        {"AR Photon Sequence",     6, 12,  2, 23,  0, true,  false, 2, 0, 1, 0.46f, 0.36f, 0.14f, 0.50f, 0.00f,  8, 0.22f},
        {"AR Starlight Harp Arp",  6, 49, 24,  6,  0, false, true,  1, 4, 1, 0.58f, 0.20f, 0.04f, 0.15f, 0.08f,  5, 0.18f},
        {"AR Trance Arena 2-Oct",  6,  1, 12, 15,  0, true,  true,  2, 4, 1, 0.50f, 0.30f, 0.10f, 0.14f, 0.10f,  0, 0.12f},
        {"AR Electro Glitch",      6, 34,  1, 21, 58, false, true,  3, 4, 1, 0.45f, 0.48f, 0.24f, 0.18f, 0.16f,  9, 0.32f},
        {"AR Formant Stepper",     6, 25, 27,  1,  0, true,  false, 9, 0, 1, 0.50f, 0.46f, 0.30f, 0.50f, 0.00f,  0, 0.20f},
        {"AR Neon Metropolis",     6, 10,  1,  7,  0, true,  true,  2, 4, 1, 0.47f, 0.32f, 0.12f, 0.14f, 0.10f, 10, 0.62f},
        {"AR Fifths Perpetuum",    6, 52,  1, 24,  0, true,  false, 2, 4, 1, 0.52f, 0.26f, 0.08f, 0.14f, 0.08f,  5, 0.16f},
        {"AR Quantum Bounce",      6, 16,  1, 12,  0, false, true,  3, 4, 1, 0.44f, 0.42f, 0.20f, 0.15f, 0.12f,  8, 0.30f},
        {"AR Velvet Chord Pulse",  6,  1,  2, 11, 44, true,  true,  2, 4, 1, 0.46f, 0.26f, 0.10f, 0.12f, 0.08f, 10, 0.55f},
        {"AR TwinPeak Bubble",     6,  9, 30,  6,  0, true,  false, 3, 7, 0, 0.43f, 0.54f, 0.38f, 0.60f, 0.44f,  2, 0.24f},
        {"AR Solar Wind Seq",      6,  1, 24, 58,  2, true,  true,  2, 4, 1, 0.49f, 0.28f, 0.10f, 0.16f, 0.10f,  3, 0.20f},
        {"AR Sub Bassline Arp",    6,  1, 54,  4,  0, false, false, 3, 0, 1, 0.36f, 0.44f, 0.10f, 0.50f, 0.00f,  4, 0.25f},
        {"AR Bell Chime Matrix",   6, 50, 20, 24,  0, false, true,  1, 4, 1, 0.64f, 0.20f, 0.06f, 0.18f, 0.08f,  0, 0.16f},
        {"AR Hyperdrive 3-Oct",    6, 12,  9,  1, 15, true,  true,  2, 4, 1, 0.51f, 0.32f, 0.12f, 0.14f, 0.10f,  4, 0.18f},
        {"AR Horizon Finale",      6,  1, 12,  2, 45, true,  true,  3, 4, 1, 0.48f, 0.28f, 0.10f, 0.14f, 0.08f, 10, 0.56f},

        // 113..128: Keys, Organs, Bells & Spectral FX
        {"KY Cathedral Drawbars",  7, 36, 37,  3,  0, true,  false, 1, 0, 1, 0.78f, 0.12f, 0.00f, 0.50f, 0.00f,  5, 0.20f},
        {"KY Jazz Rotary Organ",   7, 37, 38,  3,  0, false, false, 2, 0, 1, 0.74f, 0.16f, 0.00f, 0.50f, 0.00f,  4, 0.18f},
        {"KY Crystal FM Tines",    7, 22,  3, 19,  0, false, true,  1, 4, 1, 0.72f, 0.14f, 0.00f, 0.12f, 0.06f,  5, 0.25f},
        {"KY Warm Electric Keys",  7, 22, 39,  6,  0, true,  false, 2, 0, 1, 0.64f, 0.18f, 0.06f, 0.50f, 0.00f, 13, 0.20f},
        {"KY Harpsichord Royale",  7, 49, 48, 12,  0, false, true,  1, 4, 1, 0.80f, 0.20f, 0.08f, 0.18f, 0.10f, 10, 0.62f},
        {"KY Celestial Chimes",    7, 50, 51, 19,  3, false, true,  1, 4, 1, 0.84f, 0.18f, 0.06f, 0.20f, 0.10f,  0, 0.18f},
        {"KY Dream Synth Piano",   7, 24,  2, 22,  1, true,  true,  2, 4, 1, 0.58f, 0.22f, 0.08f, 0.14f, 0.08f,  3, 0.16f},
        {"KY Brass Poly Section",  7, 43,  1,  2, 12, true,  true,  2, 4, 1, 0.62f, 0.26f, 0.10f, 0.12f, 0.08f, 10, 0.56f},
        {"FX Warp Core Riser",     7,  9, 16, 59, 35, true,  true,  3, 7, 0, 0.35f, 0.68f, 0.45f, 0.45f, 0.60f,  0, 0.58f},
        {"FX Comb Metallic Storm", 7, 21, 51, 58, 32, true,  false, 10, 5, 1, 0.52f, 0.78f, 0.40f, 0.24f, 0.30f,  1, 0.45f},
        {"FX RingMod Scanner",     7, 19, 21, 34, 58, false, true,  3, 8, 1, 0.56f, 0.62f, 0.48f, 0.50f, 0.64f,  6, 0.40f},
        {"FX Vowel Cyber Matrix",  7, 25, 29, 35, 58, true,  true,  9, 6, 0, 0.48f, 0.60f, 0.44f, 0.58f, 0.50f,  8, 0.44f},
        {"FX Sub Drop Impact",     7, 53,  3, 59, 54, false, true,  3, 0, 1, 0.30f, 0.50f, 0.20f, 0.50f, 0.00f,  4, 0.50f},
        {"FX Bitstream Cascade",   7, 34, 20, 50, 59, false, true,  2, 4, 1, 0.66f, 0.54f, 0.32f, 0.22f, 0.20f,  9, 0.52f},
        {"FX Jetpack JetSweep",    7, 59, 58,  1,  9, true,  true,  7, 8, 1, 0.46f, 0.72f, 0.52f, 0.54f, 0.66f,  0, 0.30f},
        {"FX Singularity Portal",  7, 35, 28, 51, 58, true,  true,  3, 9, 0, 0.44f, 0.64f, 0.50f, 0.52f, 0.56f,  1, 0.42f}
    };

    for (int idx = 0; idx < 128; ++idx) {
        const auto& r = kRecipes[idx];
        ZetaPatch p = ZetaPatch::makeInit();
        std::snprintf(p.name, sizeof(p.name), "%s", r.name);

        // Oscillators 1..4
        const int waves[4] = {r.w1, r.w2, r.w3, r.w4};
        for (int o = 0; o < 4; ++o) {
            auto& op = p.oscs[static_cast<size_t>(o)];
            op.wave = waves[o];
            if (op.wave <= 0)
                continue;
            const bool isMulti = (o == 0 && r.multi1) || (o == 1 && r.multi2) || (r.cat == 0 && o == 2);
            op.mode = isMulti ? static_cast<int>(OscMode::FMulti) : static_cast<int>(OscMode::NSync);
            op.level = (o == 0) ? 0.85f : ((o == 1) ? 0.74f : ((o == 2) ? 0.58f : 0.38f));
            op.fine = (o == 1) ? 0.09f : ((o == 2) ? -0.11f : ((o == 3) ? 0.05f : 0.0f));
            op.pan = (o == 1) ? -0.24f : ((o == 2) ? 0.24f : 0.0f);
            op.phase = isMulti ? (0.32f + 0.08f * static_cast<float>(o)) : 0.0f;
            op.bus = (r.routing == 0 && o >= 2) ? 1.0f : ((r.routing == 0 && o == 1) ? 0.5f : 0.0f);
        }

        // Category-specific octave & inter-osc group voicings
        if (r.cat == 0) {
            p.oscs[2].octave = 1;
            p.oscs[3].octave = -1;
        } else if (r.cat == 1) {
            if (r.shaperIdx == 8) p.oscs[0].group = static_cast<int>(OscGroup::Sync);
            else if (r.w1 == 23)  p.oscs[0].group = static_cast<int>(OscGroup::Fm);
            if (idx == 16) { p.polyMode = 2; p.glideTime = 0.28f; }
        } else if (r.cat == 2 || r.cat == 3) {
            p.oscs[0].octave = -1;
            p.oscs[1].octave = -1;
            p.oscs[2].octave = -2;
            p.polyMode = (r.cat == 2) ? 2 : 1;
            p.glideTime = (r.cat == 2) ? 0.24f : 0.08f;
            if (idx == 24) p.oscs[0].group = static_cast<int>(OscGroup::Ring);
        } else if (r.cat == 5) {
            p.oscs[2].octave = 1;
            p.oscs[3].octave = -1;
            // Add subtle 5th & 6th harmonic layers on flagship pads
            p.oscs[4].wave = 24;
            p.oscs[4].mode = static_cast<int>(OscMode::FMulti);
            p.oscs[4].octave = 1;
            p.oscs[4].level = 0.26f;
            p.oscs[4].pan = -0.45f;
            p.oscs[5].wave = 6;
            p.oscs[5].octave = -1;
            p.oscs[5].level = 0.30f;
            p.oscs[5].pan = 0.45f;
        } else if (idx == 122) {
            p.oscs[0].group = static_cast<int>(OscGroup::Ring);
        }

        // Apply featured waveshaper on Osc 1 & 2
        p.oscs[0].shapers[static_cast<size_t>(r.shaperIdx)] = r.shaperAmt;
        if (p.oscs[1].wave > 0 && r.shaperIdx != 10 && r.shaperIdx != 11)
            p.oscs[1].shapers[static_cast<size_t>(r.shaperIdx)] = r.shaperAmt * 0.65f;

        // Dual Filters
        p.filterRouting = r.routing;
        p.filters[0].type = r.flt1;
        p.filters[0].cutoff = r.cut1;
        p.filters[0].reso = r.res1;
        p.filters[0].separation = r.sep1;
        p.filters[0].level = 0.82f;
        p.filters[0].limiter = (r.cat == 2 || r.cat == 3) ? 0.35f : 0.12f;

        p.filters[1].type = r.flt2;
        p.filters[1].cutoff = r.cut2;
        p.filters[1].reso = r.res2;
        p.filters[1].separation = (r.routing == 0) ? -r.sep1 * 0.8f : 0.0f;
        p.filters[1].level = 0.80f;

        // Envelopes (EG 1 = Filter Contour, EG 7/idx 6 = Amp EG)
        auto& eg1 = p.egs[0];
        auto& amp = p.egs[kEgAmpIdx];
        if (r.cat == 4 || r.cat == 6) { // Pluck / Arp
            amp.attack = 0.002f;
            amp.slopeTime = 0.08f;
            amp.slopeLevel = 0.85f;
            amp.decay = 0.36f;
            amp.sustain = (r.cat == 4) ? 0.12f : 0.25f;
            amp.release = 0.28f;

            eg1.attack = 0.001f;
            eg1.slopeTime = 0.06f;
            eg1.slopeLevel = 0.78f;
            eg1.decay = 0.32f;
            eg1.sustain = 0.0f;
            eg1.release = 0.24f;
            eg1.amount = 0.58f;
        } else if (r.cat == 5) { // Lush Pad
            amp.attack = 0.46f;
            amp.slopeTime = 0.25f;
            amp.slopeLevel = 0.92f;
            amp.decay = 0.65f;
            amp.sustain = 0.88f;
            amp.release = 0.62f;

            eg1.attack = 0.52f;
            eg1.decay = 0.70f;
            eg1.sustain = 0.60f;
            eg1.release = 0.58f;
            eg1.amount = 0.34f;
        } else if (r.cat == 3) { // Punchy Bass
            amp.attack = 0.001f;
            amp.slopeTime = 0.16f;
            amp.slopeLevel = 0.90f;
            amp.decay = 0.30f;
            amp.sustain = 0.42f;
            amp.release = 0.14f;

            eg1.attack = 0.001f;
            eg1.decay = 0.28f;
            eg1.sustain = 0.08f;
            eg1.release = 0.14f;
            eg1.amount = 0.52f;
        } else { // Leads, Reeses, Keys, FX
            amp.attack = (idx >= 120) ? 0.28f : 0.008f;
            amp.decay = 0.48f;
            amp.sustain = 0.90f;
            amp.release = 0.30f;

            eg1.attack = (idx >= 120) ? 0.35f : 0.015f;
            eg1.decay = 0.45f;
            eg1.sustain = 0.35f;
            eg1.release = 0.28f;
            eg1.amount = 0.38f;
        }

        // Dual-Wave Morphing LFOs
        p.lfos[0].wave1 = 3; // Sine
        p.lfos[0].wave2 = 6; // Triangle
        p.lfos[0].morph = 0.35f;
        p.lfos[0].speed = 0.54f; // ~5 Hz vibrato

        p.lfos[1].wave1 = 3;
        p.lfos[1].wave2 = 1;
        p.lfos[1].morph = 0.25f;
        p.lfos[1].speed = (r.cat == 2) ? 0.36f : 0.20f; // Slow movement

        // Curated Mod Matrix Rows
        p.modRows[0] = {8,  true, 0.0f, eg1.amount, 4,  0, 17}; // EG 1 (Log+) -> Both Filter Cutoffs
        p.modRows[1] = {1,  true, 0.0f, 0.28f,      12, 7,  7}; // LFO 1 x ModWheel -> All Osc Pitch
        p.modRows[2] = {32, true, 0.0f, 0.42f,      12, 0, 15}; // XY-X (Bipolar) -> Filter 1 Cutoff
        p.modRows[3] = {33, true, 0.0f, 0.35f,      12, 0, 23}; // XY-Y (Bipolar) -> Both Filter Separation
        p.modRows[4] = {2,  true, 0.0f, (r.cat == 2 || r.cat == 5) ? 0.24f : 0.10f, 12, 0, 46}; // LFO 2 -> All Symmetry
        p.modRows[5] = {34, true, 0.0f, 0.75f,      0,  1, 30}; // ON x Velocity -> Main Level

        // Arpeggiator on Arp category (093..112)
        if (r.cat == 6) {
            p.arp.enabled = true;
            p.arp.mode = idx % 4;
            p.arp.octaves = 1 + (idx % 3);
            p.arp.sync = 4; // 1/16
            p.arp.gate = 0.58f;
        }

        // 6-Stage Mastering FX + 7-Band Graphic EQ + Cabinet Simulator
        p.fx.distMode = (r.cat == 2) ? 2 : ((idx == 15 || idx == 35) ? 1 : 0);
        p.fx.distDrive = (r.cat == 2) ? 0.34f : 0.22f;
        p.fx.distTone = 0.68f;
        p.fx.distLevel = 0.82f;

        p.fx.modMode = (r.cat == 3) ? 0 : ((idx == 13 || idx == 81) ? 5 : 3); // 6-Voice Chorus or Phaser
        p.fx.modRate = 0.24f;
        p.fx.modDepth = 0.38f;
        p.fx.modMix = (r.cat == 3) ? 0.0f : ((r.cat == 5) ? 0.42f : 0.26f);

        p.fx.compMode = (r.cat == 2 || r.cat == 3 || r.cat == 4) ? 1 : 2;
        p.fx.compThreshold = 0.52f;
        p.fx.compRatio = 0.38f;
        p.fx.compGain = 0.24f;

        p.fx.delayMode = (r.cat == 3) ? 0 : 3; // Stereo Ping-Pong
        p.fx.delaySyncL = 5; // 1/8
        p.fx.delaySyncR = 7; // 1/8D
        p.fx.delayFeedback = (r.cat == 4 || r.cat == 6) ? 0.42f : 0.30f;
        p.fx.delayMix = (r.cat == 3) ? 0.0f : ((r.cat == 4 || r.cat == 6) ? 0.32f : 0.22f);

        p.fx.revMode = (r.cat == 3) ? 0 : ((r.cat == 5) ? 3 : 4); // Big Hall or Plate
        p.fx.revSize = (r.cat == 5) ? 0.82f : 0.66f;
        p.fx.revDamp = 0.36f;
        p.fx.revMix = (r.cat == 3) ? 0.0f : ((r.cat == 5) ? 0.38f : 0.22f);

        // 7-Band Graphic EQ sculpting (active on 100% of Bank A!)
        p.fx.eqMode = 1; // Wide 1
        p.fx.eqBands = {{
            (r.cat == 2 || r.cat == 3) ? 0.62f : 0.46f, // 63 Hz
            (r.cat == 2 || r.cat == 3) ? 0.56f : 0.48f, // 160 Hz
            0.47f,                                      // 400 Hz mud trim
            0.52f,                                      // 1 kHz
            0.55f,                                      // 2.5 kHz presence
            0.58f,                                      // 6.3 kHz clarity
            (r.cat == 0 || r.cat == 5) ? 0.60f : 0.54f  // 15 kHz air
        }};
        p.fx.cabSim = (idx == 113) ? 21 : ((idx == 24) ? 16 : 0);

        p.xyX = 0.5f;
        p.xyY = 0.5f;
        bank.push_back(p);
    }

    return bank;
}

} // namespace zeta
