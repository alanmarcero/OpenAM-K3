// SPDX-License-Identifier: MPL-2.0
#include "hw/K3Rom.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace k3 {

namespace {

constexpr uint32_t rotr32(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32u - n));
}

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

void sha256Block(uint32_t st[8], const uint8_t blk[64]) noexcept {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
        w[i] = (uint32_t(blk[i * 4]) << 24)
             | (uint32_t(blk[i * 4 + 1]) << 16)
             | (uint32_t(blk[i * 4 + 2]) << 8)
             | uint32_t(blk[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr32(w[i - 15], 7u) ^ rotr32(w[i - 15], 18u) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr32(w[i - 2], 17u) ^ rotr32(w[i - 2], 19u) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t t1 = h + s1 + ch + kSha256K[i] + w[i];
        const uint32_t s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

uint16_t rdLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}

uint32_t rdLe32(const uint8_t* p) noexcept {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

struct BitReader {
    const uint8_t* data = nullptr;
    size_t len = 0u;
    size_t pos = 0u;
    uint32_t bitBuf = 0u;
    int bitCnt = 0;

    bool readBits(int n, uint32_t& out) noexcept {
        while (bitCnt < n) {
            if (pos >= len)
                return false;
            bitBuf |= uint32_t(data[pos++]) << bitCnt;
            bitCnt += 8;
        }
        out = bitBuf & ((1u << n) - 1u);
        bitBuf >>= n;
        bitCnt -= n;
        return true;
    }

    void alignByte() noexcept {
        const int drop = bitCnt & 7;
        bitBuf >>= drop;
        bitCnt -= drop;
    }
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::array<int, 288> symbol{};

    bool build(const uint8_t* lengths, int numSyms) noexcept {
        count.fill(0);
        for (int i = 0; i < numSyms; ++i) {
            if (lengths[i] > kMaxBits)
                return false;
            ++count[lengths[i]];
        }
        if (count[0] == numSyms)
            return true;
        int left = 1;
        for (int b = 1; b <= kMaxBits; ++b) {
            left = (left << 1) - count[b];
            if (left < 0)
                return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        for (int b = 1; b < kMaxBits; ++b)
            offs[b + 1] = offs[b] + count[b];
        for (int i = 0; i < numSyms; ++i) {
            if (lengths[i] != 0u)
                symbol[offs[lengths[i]]++] = i;
        }
        return true;
    }

    bool decode(BitReader& br, int& out) const noexcept {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int b = 1; b <= kMaxBits; ++b) {
            uint32_t bit = 0u;
            if (!br.readBits(1, bit))
                return false;
            code |= static_cast<int>(bit);
            const int c = count[b];
            if (code - c < first) {
                out = symbol[index + (code - first)];
                return true;
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return false;
    }
};

bool decodeHuffmanBlock(BitReader& br, const HuffTable& litLen, const HuffTable& dist,
                        std::vector<uint8_t>& out, size_t maxOut) {
    static constexpr int kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr int kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr int kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr int kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    while (true) {
        int sym = 0;
        if (!litLen.decode(br, sym))
            return false;
        if (sym < 256) {
            if (out.size() >= maxOut)
                return false;
            out.push_back(static_cast<uint8_t>(sym));
            continue;
        }
        if (sym == 256)
            return true;
        sym -= 257;
        if (sym < 0 || sym >= 29)
            return false;
        uint32_t ex = 0u;
        if (kLenExtra[sym] > 0 && !br.readBits(kLenExtra[sym], ex))
            return false;
        const size_t copyLen = static_cast<size_t>(kLenBase[sym]) + ex;
        int dsym = 0;
        if (!dist.decode(br, dsym) || dsym < 0 || dsym >= 30)
            return false;
        uint32_t dex = 0u;
        if (kDistExtra[dsym] > 0 && !br.readBits(kDistExtra[dsym], dex))
            return false;
        const size_t back = static_cast<size_t>(kDistBase[dsym]) + dex;
        if (back == 0u || back > out.size() || out.size() + copyLen > maxOut)
            return false;
        for (size_t i = 0; i < copyLen; ++i)
            out.push_back(out[out.size() - back]);
    }
}

bool inflateRaw(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOut) {
    BitReader br{src, srcLen, 0u, 0u, 0};
    out.clear();
    out.reserve(std::min<size_t>(maxOut, 131072u));

    uint32_t bfinal = 0u;
    while (bfinal == 0u) {
        uint32_t btype = 0u;
        if (!br.readBits(1, bfinal) || !br.readBits(2, btype))
            return false;
        if (btype == 0u) {
            br.alignByte();
            uint32_t lo = 0u, nlo = 0u;
            if (!br.readBits(16, lo) || !br.readBits(16, nlo))
                return false;
            if ((lo ^ 0xFFFFu) != nlo || br.pos + lo > br.len || out.size() + lo > maxOut)
                return false;
            out.insert(out.end(), br.data + br.pos, br.data + br.pos + lo);
            br.pos += lo;
            continue;
        }
        if (btype == 1u) {
            uint8_t ll[288]{};
            uint8_t dl[32]{};
            for (int i = 0; i <= 143; ++i) ll[i] = 8u;
            for (int i = 144; i <= 255; ++i) ll[i] = 9u;
            for (int i = 256; i <= 279; ++i) ll[i] = 7u;
            for (int i = 280; i <= 287; ++i) ll[i] = 8u;
            for (int i = 0; i < 32; ++i) dl[i] = 5u;
            HuffTable lt, dt;
            if (!lt.build(ll, 288) || !dt.build(dl, 32))
                return false;
            if (!decodeHuffmanBlock(br, lt, dt, out, maxOut))
                return false;
            continue;
        }
        if (btype == 2u) {
            static constexpr int kOrder[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
            };
            uint32_t hlit = 0u, hdist = 0u, hclen = 0u;
            if (!br.readBits(5, hlit) || !br.readBits(5, hdist) || !br.readBits(4, hclen))
                return false;
            hlit += 257u;
            hdist += 1u;
            hclen += 4u;
            if (hlit > 286u || hdist > 30u)
                return false;
            uint8_t cl[19]{};
            for (uint32_t i = 0u; i < hclen; ++i) {
                uint32_t v = 0u;
                if (!br.readBits(3, v))
                    return false;
                cl[kOrder[i]] = static_cast<uint8_t>(v);
            }
            HuffTable ct;
            if (!ct.build(cl, 19))
                return false;
            uint8_t lens[320]{};
            uint32_t idx = 0u;
            const uint32_t total = hlit + hdist;
            while (idx < total) {
                int sym = 0;
                if (!ct.decode(br, sym))
                    return false;
                if (sym < 16) {
                    lens[idx++] = static_cast<uint8_t>(sym);
                    continue;
                }
                uint8_t repVal = 0u;
                uint32_t rep = 0u;
                if (sym == 16) {
                    if (idx == 0u || !br.readBits(2, rep))
                        return false;
                    repVal = lens[idx - 1u];
                    rep += 3u;
                } else if (sym == 17) {
                    if (!br.readBits(3, rep))
                        return false;
                    rep += 3u;
                } else if (sym == 18) {
                    if (!br.readBits(7, rep))
                        return false;
                    rep += 11u;
                }
                if (idx + rep > total)
                    return false;
                for (uint32_t r = 0u; r < rep; ++r)
                    lens[idx++] = repVal;
            }
            HuffTable lt, dt;
            if (!lt.build(lens, static_cast<int>(hlit))
                || !dt.build(lens + hlit, static_cast<int>(hdist)))
                return false;
            if (!decodeHuffmanBlock(br, lt, dt, out, maxOut))
                return false;
            continue;
        }
        return false;
    }
    return true;
}

void fillChipInfo(K3RomChipInfo& info, const std::string& name,
                  uint32_t crc, const uint8_t* data, size_t len, bool synth = false) {
    info.present = true;
    info.synthesizedFallback = synth;
    info.sourceName = name;
    info.crc32 = crc;
    info.sha256 = computeSha256Hex(data, len);
    info.size = len;
}

bool readFileBytes(const std::filesystem::path& p, std::vector<uint8_t>& out, size_t maxBytes) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz == 0u || sz > maxBytes)
        return false;
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return false;
    out.resize(static_cast<size_t>(sz));
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz)));
}

} // namespace

uint32_t computeCrc32(const uint8_t* data, size_t len) noexcept {
    if (data == nullptr)
        return 0u;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0u; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

std::string computeSha256Hex(const uint8_t* data, size_t len) {
    uint32_t st[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    const size_t full = (len / 64u) * 64u;
    for (size_t i = 0u; i < full; i += 64u)
        sha256Block(st, data + i);
    uint8_t tail[128]{};
    const size_t rem = len - full;
    if (rem > 0u && data != nullptr)
        std::memcpy(tail, data + full, rem);
    tail[rem] = 0x80u;
    const size_t totalTail = (rem < 56u) ? 64u : 128u;
    const uint64_t bitLen = static_cast<uint64_t>(len) * 8u;
    for (int i = 0; i < 8; ++i)
        tail[totalTail - 8u + static_cast<size_t>(i)] = static_cast<uint8_t>((bitLen >> (56 - i * 8)) & 0xFFu);
    sha256Block(st, tail);
    if (totalTail == 128u)
        sha256Block(st, tail + 64u);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64u, '0');
    for (int i = 0; i < 8; ++i) {
        for (int n = 0; n < 8; ++n)
            out[static_cast<size_t>(i * 8 + n)] = kHex[(st[i] >> ((7 - n) * 4)) & 0xFu];
    }
    return out;
}

std::string formatHex32(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08x", v);
    return buf;
}

void fillCombinationalPromFallbacks(K3RomSet& set) noexcept {
    // If user loaded a 3-ROM socketed dump (6P-16 + 6P-09 + 6P-10) without soldered PROMs 6P-11/6P-12,
    // populate their exact combinational logic truth tables.
    if (!set.prom6P11Info.present) {
        set.prom6P11.fill(0xFFu);
        for (int k = 0; k < 8; ++k) {
            for (int x = 0; x < 256; ++x) {
                const int signedDelta = (x >= 128) ? (x - 256) : x;
                const int prod = (signedDelta >= 0)
                    ? ((signedDelta * k + 4) >> 3)
                    : -(((-signedDelta) * k + 4) >> 3);
                set.prom6P11[static_cast<size_t>((k << 8) | x)] = static_cast<uint8_t>(prod & 0xFF);
            }
        }
        const uint32_t crc = computeCrc32(set.prom6P11.data(), K3RomSet::kPromSize);
        fillChipInfo(set.prom6P11Info, "6P-11 (combinational)", crc, set.prom6P11.data(), K3RomSet::kPromSize, true);
    }
    if (!set.prom6P12Info.present) {
        set.prom6P12.fill(0xFFu);
        for (int oct = 0; oct < 64; ++oct) {
            for (int p = 0; p < 64; ++p) {
                uint8_t waLo5 = 0u;
                uint8_t interp3 = 0u;
                if (oct == 0) {
                    waLo5 = static_cast<uint8_t>((p >> 2) << 1);
                    interp3 = static_cast<uint8_t>((p & 3) << 1);
                } else if (oct == 1) {
                    waLo5 = static_cast<uint8_t>(((p >> 3) << 2) | 0x01);
                    interp3 = static_cast<uint8_t>(p & 7);
                } else if (oct <= 3) {
                    waLo5 = static_cast<uint8_t>(((p >> 4) << 3) | 0x03);
                    interp3 = static_cast<uint8_t>((p >> 1) & 7);
                } else if (oct <= 7) {
                    waLo5 = static_cast<uint8_t>(((p >> 5) << 4) | 0x07);
                    interp3 = static_cast<uint8_t>((p >> 2) & 7);
                } else if (oct <= 15) {
                    waLo5 = 0x0Fu;
                    interp3 = static_cast<uint8_t>((p >> 3) & 7);
                } else {
                    waLo5 = 0x1Fu;
                    interp3 = static_cast<uint8_t>((p >> 3) & 7);
                }
                set.prom6P12[static_cast<size_t>((oct << 6) | p)] = static_cast<uint8_t>((waLo5 << 3) | interp3);
            }
        }
        const uint32_t crc = computeCrc32(set.prom6P12.data(), K3RomSet::kPromSize);
        fillChipInfo(set.prom6P12Info, "6P-12 (combinational)", crc, set.prom6P12.data(), K3RomSet::kPromSize, true);
    }
    if (set.prom6P11Info.synthesizedFallback || set.prom6P12Info.synthesizedFallback) {
        set.warning = "Loaded 3 socketed ROMs; using combinational PROM tables for 6P-11/6P-12.";
    }
}

bool ingestRomBlob(K3RomSet& set, const std::string& sourceName, const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0u)
        return false;
    const uint32_t crc = computeCrc32(data, len);
    const std::string lcName = toLowerAscii(sourceName);

    // 1. Exact factory CRC32 matches ALWAYS take priority (prevents hack ROMs in same zip from overriding original 6P-09/6P-10).
    if (len == K3RomSet::kOsSize && crc == K3RomSet::kCrc6P16) {
        std::memcpy(set.os6P16.data(), data, len);
        fillChipInfo(set.os6P16Info, sourceName, crc, data, len);
        set.firmwareRevision = "K3/K3m OS 6P-16";
        return true;
    }
    if (len == K3RomSet::kPromSize && crc == K3RomSet::kCrc6P11) {
        std::memcpy(set.prom6P11.data(), data, len);
        fillChipInfo(set.prom6P11Info, sourceName, crc, data, len);
        return true;
    }
    if (len == K3RomSet::kPromSize && crc == K3RomSet::kCrc6P12) {
        std::memcpy(set.prom6P12.data(), data, len);
        fillChipInfo(set.prom6P12Info, sourceName, crc, data, len);
        return true;
    }
    if (len == K3RomSet::kWaveSize && crc == K3RomSet::kCrc6P09) {
        std::memcpy(set.wave6P09.data(), data, len);
        fillChipInfo(set.wave6P09Info, sourceName, crc, data, len);
        return true;
    }
    if (len == K3RomSet::kWaveSize && crc == K3RomSet::kCrc6P10) {
        std::memcpy(set.wave6P10.data(), data, len);
        fillChipInfo(set.wave6P10Info, sourceName, crc, data, len);
        return true;
    }

    // 2. Secondary match for alternate/custom ROM revisions only if slot not already filled by factory CRC.
    if (len == K3RomSet::kOsSize && !set.os6P16Info.present) {
        // Check 8031 reset & IRQ vectors: 0x0000 = 0x02 (LJMP), 0x000B = 0x02 (LJMP Timer 0), 0x0023 = 0x02 (LJMP UART)
        if (data[0x0000] == 0x02u && data[0x000B] == 0x02u && data[0x0023] == 0x02u
            && lcName.find("16") != std::string::npos) {
            std::memcpy(set.os6P16.data(), data, len);
            fillChipInfo(set.os6P16Info, sourceName, crc, data, len);
            set.firmwareRevision = "K3/K3m OS (Custom)";
            return true;
        }
    }
    if (len == K3RomSet::kWaveSize && !set.wave6P09Info.present) {
        if (crc == K3RomSet::kCrcJl09 || (lcName.find("09") != std::string::npos && lcName.find("hack") == std::string::npos)) {
            std::memcpy(set.wave6P09.data(), data, len);
            fillChipInfo(set.wave6P09Info, sourceName, crc, data, len);
            return true;
        }
    }
    if (len == K3RomSet::kWaveSize && !set.wave6P10Info.present) {
        if (crc == K3RomSet::kCrcJl10 || (lcName.find("10") != std::string::npos && lcName.find("hack") == std::string::npos)) {
            std::memcpy(set.wave6P10.data(), data, len);
            fillChipInfo(set.wave6P10Info, sourceName, crc, data, len);
            return true;
        }
    }
    return false;
}

int ingestZipBytes(K3RomSet& set, const uint8_t* zipData, size_t zipLen) {
    if (zipData == nullptr || zipLen < 22u)
        return 0;

    size_t eocd = zipLen;
    const size_t minPos = (zipLen > 65557u) ? (zipLen - 65557u) : 0u;
    for (size_t i = zipLen - 22u; i >= minPos; --i) {
        if (rdLe32(zipData + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == minPos)
            break;
    }
    if (eocd == zipLen)
        return 0;

    const uint16_t entries = rdLe16(zipData + eocd + 10u);
    const uint32_t cdSize = rdLe32(zipData + eocd + 12u);
    const uint32_t cdOff = rdLe32(zipData + eocd + 16u);
    if (size_t(cdOff) + size_t(cdSize) > zipLen)
        return 0;

    struct ZipItem {
        std::string name;
        std::vector<uint8_t> bytes;
    };
    std::vector<ZipItem> extracted;
    size_t pos = cdOff;
    for (uint16_t e = 0u; e < entries; ++e) {
        if (pos + 46u > zipLen || rdLe32(zipData + pos) != 0x02014b50u)
            break;
        const uint16_t method = rdLe16(zipData + pos + 10u);
        const uint32_t compSize = rdLe32(zipData + pos + 20u);
        const uint32_t uncompSize = rdLe32(zipData + pos + 24u);
        const uint16_t nameLen = rdLe16(zipData + pos + 28u);
        const uint16_t extraLen = rdLe16(zipData + pos + 30u);
        const uint16_t cmtLen = rdLe16(zipData + pos + 32u);
        const uint32_t localOff = rdLe32(zipData + pos + 42u);
        if (pos + 46u + nameLen > zipLen)
            break;
        const std::string name(reinterpret_cast<const char*>(zipData + pos + 46u), nameLen);
        pos += 46u + nameLen + extraLen + cmtLen;

        if (uncompSize != K3RomSet::kOsSize && uncompSize != K3RomSet::kPromSize)
            continue;
        if (size_t(localOff) + 30u > zipLen || rdLe32(zipData + localOff) != 0x04034b50u)
            continue;
        const uint16_t lName = rdLe16(zipData + localOff + 26u);
        const uint16_t lExtra = rdLe16(zipData + localOff + 28u);
        const size_t dataOff = size_t(localOff) + 30u + lName + lExtra;
        if (dataOff + compSize > zipLen)
            continue;

        ZipItem item;
        item.name = name;
        if (method == 0u && compSize == uncompSize) {
            item.bytes.assign(zipData + dataOff, zipData + dataOff + uncompSize);
            extracted.push_back(std::move(item));
        } else if (method == 8u && inflateRaw(zipData + dataOff, compSize, item.bytes, uncompSize)) {
            if (item.bytes.size() == uncompSize)
                extracted.push_back(std::move(item));
        }
    }

    // Two-pass ingest: first pass places original/non-hack entries so 6P-09/6P-10 always beat jl01-09/10.
    int accepted = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& it : extracted) {
            const bool isHack = toLowerAscii(it.name).find("hack") != std::string::npos;
            if ((pass == 0 && isHack) || (pass == 1 && !isHack))
                continue;
            if (ingestRomBlob(set, it.name, it.bytes.data(), it.bytes.size()))
                ++accepted;
        }
    }
    if (set.os6P16Info.present && set.wave6P09Info.present && set.wave6P10Info.present
        && (!set.prom6P11Info.present || !set.prom6P12Info.present)) {
        fillCombinationalPromFallbacks(set);
    }
    return accepted;
}

bool ingestRomPath(K3RomSet& set, const std::string& path) {
    if (path.empty())
        return false;
    std::error_code ec;
    const std::filesystem::path p(path);
    if (!std::filesystem::exists(p, ec))
        return false;

    std::vector<uint8_t> buf;
    if (std::filesystem::is_regular_file(p, ec)) {
        if (!readFileBytes(p, buf, 16u * 1024u * 1024u))
            return false;
        if (buf.size() >= 4u && rdLe32(buf.data()) == 0x04034b50u)
            return ingestZipBytes(set, buf.data(), buf.size()) > 0;
        const bool ok = ingestRomBlob(set, p.filename().string(), buf.data(), buf.size());
        if (set.os6P16Info.present && set.wave6P09Info.present && set.wave6P10Info.present
            && (!set.prom6P11Info.present || !set.prom6P12Info.present)) {
            fillCombinationalPromFallbacks(set);
        }
        return ok;
    }

    if (!std::filesystem::is_directory(p, ec))
        return false;

    std::vector<std::filesystem::path> entries;
    for (auto it = std::filesystem::recursive_directory_iterator(p, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
        if (it.depth() > 3) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec))
            entries.push_back(it->path());
    }
    std::sort(entries.begin(), entries.end());

    int hits = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& file : entries) {
            const bool isHack = toLowerAscii(file.string()).find("hack") != std::string::npos;
            if ((pass == 0 && isHack) || (pass == 1 && !isHack))
                continue;
            if (!readFileBytes(file, buf, 16u * 1024u * 1024u))
                continue;
            if (buf.size() >= 4u && rdLe32(buf.data()) == 0x04034b50u) {
                hits += ingestZipBytes(set, buf.data(), buf.size());
                continue;
            }
            if (ingestRomBlob(set, file.filename().string(), buf.data(), buf.size()))
                ++hits;
        }
    }
    if (set.os6P16Info.present && set.wave6P09Info.present && set.wave6P10Info.present
        && (!set.prom6P11Info.present || !set.prom6P12Info.present)) {
        fillCombinationalPromFallbacks(set);
    }
    return hits > 0;
}

std::vector<std::string> defaultRomSearchPaths() {
    std::vector<std::string> out;
    if (const char* env = std::getenv("OPENAM_K3_ROM_DIR")) {
        if (*env != '\0')
            out.emplace_back(env);
    }
    std::filesystem::path home;
#if defined(_WIN32)
    if (const char* up = std::getenv("USERPROFILE"))
        home = up;
#else
    if (const char* h = std::getenv("HOME"))
        home = h;
#endif
    if (!home.empty()) {
        const auto docs = home / "Documents";
        out.push_back((docs / "Alan Marcero" / "OpenAM-K3" / "ROMs").string());
        out.push_back((docs / "OpenAM-K3" / "ROMs").string());
    }
    return out;
}

} // namespace k3
