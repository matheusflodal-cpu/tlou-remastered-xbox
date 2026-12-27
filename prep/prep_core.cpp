// prepare.py, link_modules.py and content_profile.py in C++ (see tlou_prep.h).
#include "tlou_prep.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

namespace tlouprep {

// ---- bytes ----

namespace {
FileAccess g_access;
}

void SetFileAccess(FileAccess access) { g_access = std::move(access); }

Bytes ReadFile(const fs::path& path) {
    if (g_access.read) return g_access.read(path);
    std::ifstream f(path, std::ios::binary);
    if (!f) throw Error("cannot open " + path.u8string());
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    f.seekg(0);
    Bytes data(size);
    if (size && !f.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size)))
        throw Error("cannot read " + path.u8string());
    return data;
}

void WriteFile(const fs::path& path, const Bytes& data) {
    if (g_access.write) return g_access.write(path, data);
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    const fs::path temp = path.u8string() + ".part";
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        if (!f) throw Error("cannot write " + path.u8string());
        f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!f) throw Error("cannot write " + path.u8string());
    }
    std::error_code ec;
    fs::remove(path, ec);
    fs::rename(temp, path);
}

namespace {

std::string Hex(uint64_t v) {
    std::ostringstream s;
    s << "0x" << std::hex << v;
    return s.str();
}

// prepare.span: a checked slice.
void Check(const Bytes& data, uint64_t offset, uint64_t size) {
    if (offset > data.size() || size > data.size() - offset)
        throw Error("out of bounds: " + Hex(offset) + "+" + Hex(size) + " / " + Hex(data.size()));
}
Bytes Span(const Bytes& data, uint64_t offset, uint64_t size) {
    Check(data, offset, size);
    return Bytes(data.begin() + static_cast<ptrdiff_t>(offset), data.begin() + static_cast<ptrdiff_t>(offset + size));
}
template <class T> T Get(const Bytes& data, uint64_t offset) {
    Check(data, offset, sizeof(T));
    T v;
    std::memcpy(&v, data.data() + offset, sizeof(T));   // little-endian hosts only (x86-64, ARM64)
    return v;
}
template <class T> void Put(Bytes& data, uint64_t offset, T v) {
    Check(data, offset, sizeof(T));
    std::memcpy(data.data() + offset, &v, sizeof(T));
}
template <class T> void Append(Bytes& out, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}
void AppendBytes(Bytes& out, const Bytes& b) { out.insert(out.end(), b.begin(), b.end()); }
void AppendName(Bytes& out, const std::string& name, const char* what) {
    if (name.size() >= 128) throw Error(what);
    Bytes field(128, 0);
    std::memcpy(field.data(), name.data(), name.size());
    AppendBytes(out, field);
}

// A NUL-terminated ASCII string at `offset` of `table` (prepare.string).
std::string CString(const Bytes& table, uint64_t offset) {
    Check(table, offset, 1);
    const auto begin = table.begin() + static_cast<ptrdiff_t>(offset);
    const auto end = std::find(begin, table.end(), 0);
    if (end == table.end()) throw Error("substring not found");
    for (auto it = begin; it != end; ++it)
        if (*it >= 0x80) throw Error("'ascii' codec can't decode a string");
    return std::string(begin, end);
}

std::string Lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---- SHA-1 and SHA-256 ----

uint32_t Rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
uint32_t Ror(uint32_t v, int n) { return v >> n | v << (32 - n); }

Bytes Padded(const uint8_t* data, size_t size) {
    Bytes m(data, data + size);
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    const uint64_t bits = static_cast<uint64_t>(size) * 8;
    for (int i = 7; i >= 0; i--) m.push_back(static_cast<uint8_t>(bits >> (8 * i)));
    return m;
}

void Sha1(const uint8_t* data, size_t size, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    const Bytes m = Padded(data, size);
    for (size_t block = 0; block < m.size(); block += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(m[block + 4 * i]) << 24 | uint32_t(m[block + 4 * i + 1]) << 16 |
                   uint32_t(m[block + 4 * i + 2]) << 8 | m[block + 4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
            else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
            else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
            else f = b ^ c ^ d, k = 0xCA62C1D6;
            const uint32_t t = Rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = Rol(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    for (int i = 0; i < 20; i++) out[i] = static_cast<uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
}

} // namespace

void Sha256(const uint8_t* data, size_t size, uint8_t out[32]) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    auto block = [&](const uint8_t* p) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; i++) {
            const uint32_t s0 = Ror(w[i - 15], 7) ^ Ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = Ror(w[i - 2], 17) ^ Ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            const uint32_t t1 = hh + (Ror(e, 6) ^ Ror(e, 11) ^ Ror(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (Ror(a, 2) ^ Ror(a, 13) ^ Ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
    };
    // The whole blocks straight from the input (the image is hundreds of MiB), then the tail.
    const size_t whole = size / 64 * 64;
    for (size_t i = 0; i < whole; i += 64) block(data + i);
    Bytes tail = Padded(data + whole, size - whole);
    const uint64_t bits = static_cast<uint64_t>(size) * 8;
    for (int i = 0; i < 8; i++) tail[tail.size() - 1 - i] = static_cast<uint8_t>(bits >> (8 * i));
    for (size_t i = 0; i < tail.size(); i += 64) block(tail.data() + i);
    for (int i = 0; i < 32; i++) out[i] = static_cast<uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
}

std::string Sha256Hex(const uint8_t* data, size_t size) {
    uint8_t d[32];
    Sha256(data, size, d);
    static const char* digits = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) s += digits[b >> 4], s += digits[b & 15];
    return s;
}

std::string Nid(const std::string& name) {
    static const uint8_t salt[16] = {0x51, 0x8d, 0x64, 0xa6, 0x35, 0xde, 0xd8, 0xc1,
                                     0xe6, 0xb0, 0x39, 0xb1, 0xc3, 0xe5, 0x52, 0x30};
    Bytes input(name.begin(), name.end());
    input.insert(input.end(), salt, salt + 16);
    uint8_t digest[20];
    Sha1(input.data(), input.size(), digest);
    uint8_t v[8];
    for (int i = 0; i < 8; i++) v[i] = digest[7 - i];
    // base64 of 8 bytes: 11 characters and one '=' (stripped); '/' becomes '-'.
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
    std::string s;
    for (int i = 0; i < 8; i += 3) {
        const uint32_t n = uint32_t(v[i]) << 16 | (i + 1 < 8 ? uint32_t(v[i + 1]) << 8 : 0) | (i + 2 < 8 ? v[i + 2] : 0);
        const int chars = std::min(4, (8 - i) * 8 / 6 + 1);
        for (int c = 0; c < chars; c++) s += b64[(n >> (18 - 6 * c)) & 63];
    }
    return s;
}

std::string EncodeId(uint64_t value) {
    static const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
    std::string result(1, alphabet[value & 63]);
    value >>= 6;
    while (value) {
        result.insert(result.begin(), alphabet[value & 63]);
        value >>= 6;
    }
    return result;
}

// ---- param.sfo ----

std::map<std::string, SfoValue> ParseSfo(const Bytes& data) {
    const uint32_t magic = Get<uint32_t>(data, 0);
    if (magic != 0x46535000) throw Error("bad SFO signature");
    const uint32_t keys = Get<uint32_t>(data, 8), values = Get<uint32_t>(data, 12), count = Get<uint32_t>(data, 16);
    std::map<std::string, SfoValue> result;
    for (uint32_t i = 0; i < count; i++) {
        const uint64_t at = 20 + uint64_t(i) * 16;
        const uint16_t key = Get<uint16_t>(data, at), fmt = Get<uint16_t>(data, at + 2);
        const uint32_t size = Get<uint32_t>(data, at + 4), off = Get<uint32_t>(data, at + 12);
        const uint64_t k0 = uint64_t(keys) + key;
        const auto kend = std::find(data.begin() + static_cast<ptrdiff_t>(std::min<uint64_t>(k0, data.size())), data.end(), 0);
        if (kend == data.end()) throw Error("bad SFO key");
        const std::string name(data.begin() + static_cast<ptrdiff_t>(k0), kend);
        const Bytes v = Span(data, uint64_t(values) + off, size);
        if (fmt == 0x404) {
            if (v.size() != 4) throw Error("bad SFO integer");
            uint32_t n;
            std::memcpy(&n, v.data(), 4);
            result[name] = n;
        } else {
            size_t n = v.size();
            while (n && v[n - 1] == 0) n--;
            result[name] = std::string(v.begin(), v.begin() + static_cast<ptrdiff_t>(n));
        }
    }
    return result;
}

std::string SfoString(const std::map<std::string, SfoValue>& sfo, const std::string& key) {
    const auto it = sfo.find(key);
    if (it == sfo.end() || !std::holds_alternative<std::string>(it->second)) return {};
    return std::get<std::string>(it->second);
}

// ---- SELF ----

SelfFile ParseSelf(const Bytes& data) {
    if (Span(data, 0, 4) != Bytes{0x4f, 0x15, 0x3d, 0x1d}) throw Error("expected PS4 SELF");
    const uint16_t count = Get<uint16_t>(data, 24);
    const uint64_t base = 32 + uint64_t(count) * 32;
    const Bytes ident = Span(data, base, 16);
    if (!(ident[0] == 0x7f && ident[1] == 'E' && ident[2] == 'L' && ident[3] == 'F' && ident[4] == 2 &&
          ident[5] == 1 && ident[6] == 1) || Get<uint16_t>(data, base + 18) != 62)
        throw Error("expected little-endian x86-64 ELF");
    SelfFile self;
    self.entry = Get<uint64_t>(data, base + 24);
    self.phoff = Get<uint64_t>(data, base + 32);
    const uint16_t phentsize = Get<uint16_t>(data, base + 54), phnum = Get<uint16_t>(data, base + 56);
    Check(data, base, 64);
    if (phentsize != 56 || !(0 < phnum && phnum < 256)) throw Error("unsupported program headers");
    for (int i = 0; i < phnum; i++) {
        const uint64_t at = base + self.phoff + uint64_t(i) * 56;
        Check(data, at, 56);
        ProgramHeader p;
        p.type = Get<uint32_t>(data, at), p.flags = Get<uint32_t>(data, at + 4);
        p.offset = Get<uint64_t>(data, at + 8), p.vaddr = Get<uint64_t>(data, at + 16);
        p.paddr = Get<uint64_t>(data, at + 24), p.filesz = Get<uint64_t>(data, at + 32);
        p.memsz = Get<uint64_t>(data, at + 40), p.align = Get<uint64_t>(data, at + 48);
        self.ph.push_back(p);
    }
    uint64_t end = 0;
    for (const auto& p : self.ph) end = std::max(end, p.offset + p.filesz);
    if (end > 512ull * 1024 * 1024) throw Error("probe image exceeds 512 MiB limit");
    self.elf.assign(end, 0);
    const uint64_t header_end = self.phoff + uint64_t(phnum) * 56;
    {
        const Bytes h = Span(data, base, header_end);
        if (h.size() > self.elf.size()) self.elf.resize(h.size());   // Python's slice assignment grows
        std::copy(h.begin(), h.end(), self.elf.begin());
    }
    std::vector<std::pair<uint64_t, uint64_t>> covered = {{0, header_end}};
    for (int i = 0; i < count; i++) {
        const uint64_t at = 32 + uint64_t(i) * 32;
        const uint64_t flags = Get<uint64_t>(data, at), off = Get<uint64_t>(data, at + 8),
                       size = Get<uint64_t>(data, at + 16), mem = Get<uint64_t>(data, at + 24);
        if (!(flags & 0x800)) continue;
        if (flags & 10) throw Error("encrypted/compressed SELF segment is unsupported");
        const uint64_t index = (flags >> 20) & 4095;
        if (index >= self.ph.size()) throw Error("invalid segment index");
        const auto& p = self.ph[index];
        if (size != p.filesz || size != mem) throw Error("unsupported blocked segment layout");
        Check(data, off, size);
        if (p.offset + size > self.elf.size()) self.elf.resize(p.offset + size);
        std::copy(data.begin() + static_cast<ptrdiff_t>(off), data.begin() + static_cast<ptrdiff_t>(off + size),
                  self.elf.begin() + static_cast<ptrdiff_t>(p.offset));
        covered.emplace_back(p.offset, p.offset + size);
    }
    for (size_t i = 0; i < self.ph.size(); i++) {
        const auto& p = self.ph[i];
        if (!p.filesz) continue;
        bool inside = false;
        for (const auto& [a, z] : covered) inside |= a <= p.offset && p.offset + p.filesz <= z;
        if (!inside) {
            self.missing.push_back(static_cast<int>(i));
            if (p.type == 1 || p.type == 2 || p.type == 0x61000000 || p.type == 0x61000010)
                throw Error("required segment " + std::to_string(i) + " is unavailable");
        }
    }
    return self;
}

namespace {

const ProgramHeader& FindPh(const SelfFile& self, uint32_t type, const char* what) {
    for (const auto& p : self.ph)
        if (p.type == type) return p;
    throw Error(std::string("no ") + what + " program header");
}

struct DynSymbol {
    std::string name;
    int type = 0, binding = 0;
    uint16_t section = 0;
    uint64_t value = 0, size = 0;
};

// The dynamic tags until DT_NULL (prepare.py / link_modules.module), and the dynlib data blob.
struct Dynamic {
    std::vector<std::pair<uint64_t, uint64_t>> list;
    std::map<uint64_t, uint64_t> tags;           // the last value of a tag (Python's dict)
    Bytes blob, strings;
    uint64_t Tag(uint64_t tag) const {
        const auto it = tags.find(tag);
        if (it == tags.end()) throw Error("missing dynamic tag " + Hex(tag));
        return it->second;
    }
};

Dynamic ReadDynamic(const SelfFile& self, bool stop_at_null = true) {
    Dynamic d;
    const auto& dp = FindPh(self, 2, "dynamic");
    for (uint64_t pos = dp.offset; pos < dp.offset + dp.filesz; pos += 16) {
        const uint64_t tag = Get<uint64_t>(self.elf, pos), value = Get<uint64_t>(self.elf, pos + 8);
        if (tag == 0 && stop_at_null) break;
        d.list.emplace_back(tag, value);
        d.tags[tag] = value;
    }
    const auto& lib = FindPh(self, 0x61000000, "dynlib data");
    d.blob = Span(self.elf, lib.offset, lib.filesz);
    d.strings = Span(d.blob, d.Tag(0x61000035), d.Tag(0x61000037));
    return d;
}

std::vector<DynSymbol> ReadSymbols(const Dynamic& d, bool check_size) {
    const Bytes syms = Span(d.blob, d.Tag(0x61000039), d.Tag(0x6100003f));
    if (check_size && syms.size() % 24) throw Error("bad symbol table size");
    std::vector<DynSymbol> out;
    for (uint64_t pos = 0; pos < syms.size(); pos += 24) {
        DynSymbol s;
        const uint32_t name = Get<uint32_t>(syms, pos);
        const uint8_t info = Get<uint8_t>(syms, pos + 4);
        s.section = Get<uint16_t>(syms, pos + 6);
        s.value = Get<uint64_t>(syms, pos + 8);
        s.size = Get<uint64_t>(syms, pos + 16);
        s.type = info & 15, s.binding = info >> 4;
        s.name = CString(d.strings, name);
        out.push_back(std::move(s));
    }
    return out;
}

struct Reloc {
    uint64_t target;
    uint32_t kind;
    uint32_t sym;
    int64_t addend;
};
std::vector<Reloc> ReadRelocs(const Dynamic& d, bool check_size) {
    std::vector<Reloc> out;
    for (auto [ot, st] : {std::pair<uint64_t, uint64_t>{0x61000029, 0x6100002d}, {0x6100002f, 0x61000031}}) {
        const Bytes table = Span(d.blob, d.Tag(ot), d.Tag(st));
        if (check_size && table.size() % 24) throw Error("bad relocation table size");
        for (uint64_t pos = 0; pos < table.size(); pos += 24) {
            const uint64_t info = Get<uint64_t>(table, pos + 8);
            out.push_back({Get<uint64_t>(table, pos), static_cast<uint32_t>(info), static_cast<uint32_t>(info >> 32),
                           Get<int64_t>(table, pos + 16)});
        }
    }
    return out;
}

bool Mapped(const std::vector<ProgramHeader>& loads, uint64_t addr, uint64_t size = 8) {
    for (const auto& p : loads)
        if (p.vaddr <= addr && addr + size <= p.vaddr + p.memsz) return true;
    return false;
}

std::vector<ProgramHeader> Loads(const SelfFile& self) {
    std::vector<ProgramHeader> loads;
    for (const auto& p : self.ph)
        if (p.type == 1 || p.type == 0x61000010) loads.push_back(p);
    return loads;
}

// prepare.inspect_libc: is this dump's _init_env exactly RET?
bool InitEnvIsRet(const Bytes& source) {
    const SelfFile self = ParseSelf(source);
    const Dynamic d = ReadDynamic(self, false);  // inspect_libc reads every entry (no DT_NULL stop)
    const Bytes syms = Span(d.blob, d.Tag(0x61000039), d.Tag(0x6100003f));
    const std::string init_env = Nid("_init_env"), ios_init = Nid("_ZNSt8ios_base4InitC1Ev");
    bool is_ret = false;
    for (uint64_t pos = 0; pos < syms.size(); pos += 24) {
        const uint32_t name = Get<uint32_t>(syms, pos);
        const uint8_t info = Get<uint8_t>(syms, pos + 4);
        const uint16_t section = Get<uint16_t>(syms, pos + 6);
        const uint64_t value = Get<uint64_t>(syms, pos + 8), size = Get<uint64_t>(syms, pos + 16);
        Check(d.strings, name, 1);
        const std::string symbol = CString(d.strings, name);
        const std::string key = symbol.substr(0, symbol.find('#'));
        if ((key != init_env && key != ios_init) || !section || (info & 15) != 2) continue;
        const ProgramHeader* code_ph = nullptr;
        for (const auto& p : self.ph)
            if (p.type == 1 && (p.flags & 1) && p.vaddr <= value && value < p.vaddr + p.filesz) {
                code_ph = &p;
                break;
            }
        if (!code_ph) throw Error("libc: symbol outside its code");
        const Bytes code = Span(self.elf, code_ph->offset + value - code_ph->vaddr, size);
        if (key == init_env) is_ret = code == Bytes{0xc3};
    }
    return is_ret;
}

} // namespace

// ---- the view of the game and its update ----

namespace {

std::vector<std::pair<std::string, bool>> List(const fs::path& folder) {
    if (g_access.list) return g_access.list(folder);
    std::vector<std::pair<std::string, bool>> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        std::error_code e2;
        out.emplace_back(entry.path().filename().u8string(), entry.is_directory(e2));
    }
    if (ec) throw Error("cannot list " + folder.u8string() + ": " + ec.message());
    return out;
}

bool IsFile(const fs::path& file) {
    if (g_access.is_file) return g_access.is_file(file);
    std::error_code ec;
    return fs::is_regular_file(file, ec);
}

// Every file under `folder`, as paths relative to `layer` ('/' separated) and the full path.
void Walk(const fs::path& layer, const std::string& relative, std::map<std::string, fs::path>& files) {
    const fs::path folder = layer / fs::u8path(relative);
    for (const auto& [name, is_folder] : List(folder)) {
        if (name == "." || name == "..") continue;
        const std::string child = relative + "/" + name;
        if (is_folder) Walk(layer, child, files);
        else files[Lower(child)] = folder / fs::u8path(name);
    }
}

} // namespace

GameView GameView::Make(const fs::path& game, const fs::path& update) {
    GameView v;
    v.game = game, v.update = update;
    std::vector<fs::path> layers = {game};
    if (!update.empty()) layers.push_back(update);
    for (const auto& layer : layers) {
        for (const auto& [name, is_folder] : List(layer)) {
            const std::string lower = Lower(name);
            if (!is_folder && lower == "eboot.bin") v.files["eboot.bin"] = layer / fs::u8path(name);
            else if (is_folder && (lower == "sce_module" || lower == "sce_sys")) Walk(layer, name, v.files);
        }
    }
    return v;
}

fs::path GameView::Find(const std::string& relative) const {
    const auto it = files.find(Lower(relative));
    if (it == files.end()) throw Error(relative + " is missing from the game folder");
    return it->second;
}

fs::path FindUpdate(const fs::path& game) {
    for (const char* suffix : {"-patch", "-update"}) {
        const fs::path candidate = game.parent_path() / fs::u8path(game.filename().u8string() + suffix);
        if (IsFile(candidate / "eboot.bin") && IsFile(candidate / "sce_sys" / "param.sfo")) return candidate;
    }
    return {};
}

// ---- prepare.py ----

BootImage Prepare(const GameView& view, const Log& log) {
    const Bytes source = ReadFile(view.Find("eboot.bin"));
    SelfFile self = ParseSelf(source);
    const auto loads = Loads(self);
    uint64_t size = 0;
    for (const auto& p : loads) size = std::max(size, p.vaddr + p.memsz);
    if (size > 512ull * 1024 * 1024 || !Mapped(loads, self.entry, 1)) throw Error("invalid memory image");
    Bytes image(size, 0);
    for (const auto& p : loads) {
        if (p.filesz > p.memsz) throw Error("segment file size exceeds memory size");
        Check(self.elf, p.offset, p.filesz);
        std::copy(self.elf.begin() + static_cast<ptrdiff_t>(p.offset),
                  self.elf.begin() + static_cast<ptrdiff_t>(p.offset + p.filesz),
                  image.begin() + static_cast<ptrdiff_t>(p.vaddr));
    }
    const Dynamic d = ReadDynamic(self);
    const auto symbols = ReadSymbols(d, true);
    struct Out { uint64_t target, kind; int64_t value, addend; };
    std::vector<Out> relocs;
    std::vector<uint32_t> import_order;
    std::map<uint32_t, size_t> imports;
    for (const auto& r : ReadRelocs(d, true)) {
        if (!Mapped(loads, r.target)) throw Error("relocation outside mapped segments: " + Hex(r.target));
        if (r.kind == 8) {
            relocs.push_back({r.target, 0, r.addend, 0});
        } else if (r.kind == 1 || r.kind == 6 || r.kind == 7) {
            if (r.sym >= symbols.size()) throw Error("list index out of range");
            const auto& s = symbols[r.sym];
            if (s.section) {
                if (s.section == 0xfff1) Put<uint64_t>(image, r.target, s.value + uint64_t(r.addend));
                else relocs.push_back({r.target, 0, static_cast<int64_t>(s.value + uint64_t(r.addend)), 0});
            } else {
                if (!imports.count(r.sym)) imports[r.sym] = import_order.size(), import_order.push_back(r.sym);
                const uint64_t kind = s.type == 1 ? 2 : 1;
                if ((kind == 1 && r.addend) || !(0 <= r.addend && r.addend < 4096)) throw Error("unsupported import addend");
                relocs.push_back({r.target, kind, static_cast<int64_t>(imports[r.sym]), r.addend});
            }
        } else {
            throw Error("unsupported relocation " + std::to_string(r.kind));
        }
    }
    BootImage boot;
    for (uint32_t i : import_order) boot.imports.push_back(symbols[i].name);
    boot.init_env_is_ret = InitEnvIsRet(ReadFile(view.Find("sce_module/libc.prx")));
    Bytes& f = boot.file;
    f.reserve(size + 4096 + relocs.size() * 32 + boot.imports.size() * 128);
    const char magic[8] = {'G', '3', 'P', 'R', 'O', 'B', 'E', '2'};
    f.insert(f.end(), magic, magic + 8);
    for (uint64_t v : {size, self.entry, uint64_t(loads.size()), uint64_t(relocs.size()), uint64_t(boot.imports.size()),
                       uint64_t(boot.init_env_is_ret)})
        Append(f, v);
    for (const auto& p : loads) Append(f, p.vaddr), Append(f, p.memsz), Append(f, uint64_t(p.flags));
    for (const auto& name : boot.imports) AppendName(f, name, "import name too long");
    for (const auto& r : relocs) Append(f, r.target), Append(f, r.kind), Append(f, r.value), Append(f, r.addend);
    AppendBytes(f, image);
    boot.relocations = relocs.size();
    boot.elf = std::move(self.elf);
    if (log)
        log("eboot: entry " + Hex(self.entry) + ", image " + std::to_string(size) + " bytes, " +
            std::to_string(boot.imports.size()) + " imports, " + std::to_string(relocs.size()) +
            " relocations; libc _init_env is RET: " + (boot.init_env_is_ret ? "yes" : "no"));
    return boot;
}

// ---- link_modules.py ----

namespace {

// (NID, (library, version), (module, version)); none for plain names such as module_start.
struct Identity {
    std::string nid, library, module;
    uint64_t library_version = 0, module_version = 0;
    auto Key() const { return std::tie(nid, library, library_version, module, module_version); }
    bool operator<(const Identity& o) const { return Key() < o.Key(); }
    bool operator==(const Identity& o) const { return Key() == o.Key(); }
};
using MaybeIdentity = std::optional<Identity>;

struct Module {
    SelfFile self;
    Dynamic dyn;
    std::vector<DynSymbol> symbols;
    std::vector<MaybeIdentity> identities;       // per symbol
    std::vector<Reloc> relocs;
    std::map<std::string, std::pair<std::string, uint64_t>> libraries, modules;
    std::string sha256;

    MaybeIdentity IdentityOf(const std::string& name) const {
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
            const size_t at = name.find('#', start);
            parts.push_back(name.substr(start, at == std::string::npos ? std::string::npos : at - start));
            if (at == std::string::npos) break;
            start = at + 1;
        }
        if (parts.size() != 3) return std::nullopt;
        const auto lib = libraries.find(parts[1]);
        const auto mod = modules.find(parts[2]);
        if (lib == libraries.end() || mod == modules.end()) throw Error("unknown library or module ID in " + name);
        return Identity{parts[0], lib->second.first, mod->second.first, lib->second.second, mod->second.second};
    }
};

Module LoadModule(const fs::path& path) {
    Module m;
    const Bytes source = ReadFile(path);
    m.sha256 = Sha256Hex(source.data(), source.size());
    m.self = ParseSelf(source);
    m.dyn = ReadDynamic(m.self);
    for (const auto& [tag, value] : m.dyn.list) {
        if (tag == 0x61000013 || tag == 0x61000015 || tag == 0x6100000d || tag == 0x6100000f) {
            auto& table = (tag == 0x61000013 || tag == 0x61000015) ? m.libraries : m.modules;
            const std::string key = EncodeId(value >> 48);
            const std::pair<std::string, uint64_t> identity{CString(m.dyn.strings, value & 0xffffffff), (value >> 32) & 65535};
            const auto it = table.find(key);
            if (it != table.end() && it->second != identity) throw Error("conflicting module/library IDs");
            table[key] = identity;
        }
    }
    m.symbols = ReadSymbols(m.dyn, false);
    for (const auto& s : m.symbols) m.identities.push_back(s.name.empty() ? std::nullopt : m.IdentityOf(s.name));
    m.relocs = ReadRelocs(m.dyn, false);
    return m;
}

std::string Canonical(const MaybeIdentity& id, const std::string& fallback) {
    return id ? id->nid + "#" + id->library : fallback;
}

// Python's insertion-ordered dict of identities (None included).
struct IdentityTable {
    std::vector<MaybeIdentity> order;
    std::map<MaybeIdentity, size_t> index;
    bool Has(const MaybeIdentity& k) const { return index.count(k) != 0; }
    void Set(const MaybeIdentity& k, size_t v) {
        if (!index.count(k)) order.push_back(k);
        index[k] = v;
    }
};

size_t PatchFsLoads(Bytes& image, const std::vector<ProgramHeader>& ph, uint64_t base) {
    static const uint8_t fs_load[9] = {0x64, 0x48, 0x8b, 0x04, 0x25, 0, 0, 0, 0};   // mov rax, fs:[0]
    size_t patched = 0;
    for (const auto& p : ph) {
        if (p.type != 1 || !(p.flags & 1)) continue;
        const uint64_t start = base + p.vaddr, end = std::min<uint64_t>(base + p.vaddr + p.filesz, image.size());
        if (start >= end) continue;
        auto it = image.begin() + static_cast<ptrdiff_t>(start);
        const auto stop = image.begin() + static_cast<ptrdiff_t>(end);
        while ((it = std::search(it, stop, fs_load, fs_load + 9)) != stop) {
            *it = 0x65;
            patched++;
            it += 9;
        }
    }
    return patched;
}

} // namespace

LinkedImage Link(const GameView& view, const Bytes& raw, const Log& log, const std::vector<std::string>& module_names) {
    const Module main = LoadModule(view.Find("eboot.bin"));
    const char expect[8] = {'G', '3', 'P', 'R', 'O', 'B', 'E', '2'};
    if (raw.size() < 56 || std::memcmp(raw.data(), expect, 8) != 0) throw Error("linker expects freshly prepared G3PROBE2");
    const uint64_t size = Get<uint64_t>(raw, 8), entry = Get<uint64_t>(raw, 16), ns = Get<uint64_t>(raw, 24),
                   nr = Get<uint64_t>(raw, 32), ni = Get<uint64_t>(raw, 40), flags = Get<uint64_t>(raw, 48);
    uint64_t pos = 56;
    struct Segment { uint64_t address, size, flags; };
    std::vector<Segment> segments;
    for (uint64_t i = 0; i < ns; i++)
        segments.push_back({Get<uint64_t>(raw, pos + i * 24), Get<uint64_t>(raw, pos + i * 24 + 8), Get<uint64_t>(raw, pos + i * 24 + 16)});
    pos += ns * 24;
    std::vector<std::string> names;
    for (uint64_t i = 0; i < ni; i++) {
        const Bytes field = Span(raw, pos + i * 128, 128);
        names.emplace_back(field.begin(), std::find(field.begin(), field.end(), 0));
    }
    pos += ni * 128;
    struct Out { uint64_t target, kind, value, addend; };
    std::vector<Out> relocs;
    for (uint64_t i = 0; i < nr; i++) {
        const uint64_t at = pos + i * 32;
        relocs.push_back({Get<uint64_t>(raw, at), Get<uint64_t>(raw, at + 8), Get<uint64_t>(raw, at + 16), Get<uint64_t>(raw, at + 24)});
    }
    pos += nr * 32;
    Bytes image = Span(raw, pos, size);
    if (pos + size != raw.size()) throw Error("unexpected boot trailer");

    IdentityTable identities;
    for (size_t i = 0; i < names.size(); i++) identities.Set(main.IdentityOf(names[i]), i);
    for (auto& name : names) name = Canonical(main.IdentityOf(name), name);
    auto imported = [&](const MaybeIdentity& key) {
        if (!identities.Has(key)) {
            if (!key) throw Error("an import without a name");
            identities.Set(key, names.size());
            names.push_back(Canonical(key, {}));
        }
        return identities.index[key];
    };

    struct Export { uint64_t address, kind; std::string file; };
    std::map<Identity, Export> exports;
    std::map<std::pair<std::string, std::string>, std::vector<Export>> by_nid;
    struct TableEntry { std::string file; uint64_t base, size, init, tls_address, tls_memsz, tls_filesz, tls_module; };
    std::vector<TableEntry> table;
    uint64_t base = (size + 65535) & ~uint64_t(65535);
    size_t fs_patched = PatchFsLoads(image, main.self.ph, 0);
    uint64_t tls_module = 2;
    for (const auto& filename : module_names) {
        const Module m = LoadModule(view.Find("sce_module/" + filename));
        const auto loads = Loads(m.self);
        uint64_t modsize = 0;
        for (const auto& p : loads) modsize = std::max(modsize, p.vaddr + p.memsz);
        if (base + modsize > 512ull * 1024 * 1024) throw Error("linked image exceeds probe limit");
        if (base + modsize > image.size()) image.resize(base + modsize, 0);
        for (const auto& p : loads) {
            if (p.filesz > p.memsz) throw Error(filename + ": invalid segment size");
            Check(m.self.elf, p.offset, p.filesz);
            std::copy(m.self.elf.begin() + static_cast<ptrdiff_t>(p.offset),
                      m.self.elf.begin() + static_cast<ptrdiff_t>(p.offset + p.filesz),
                      image.begin() + static_cast<ptrdiff_t>(base + p.vaddr));
            segments.push_back({base + p.vaddr, p.memsz, p.flags});
        }
        const ProgramHeader* tls = nullptr;
        for (const auto& p : m.self.ph)
            if (p.type == 7) { tls = &p; break; }
        uint64_t module_id = 0;
        if (tls) {
            if (tls->filesz > tls->memsz || !Mapped(loads, tls->vaddr, tls->memsz)) throw Error(filename + ": unsupported TLS layout");
            module_id = tls_module++;
        }
        for (auto r : m.relocs) {
            if (!Mapped(loads, r.target)) throw Error(filename + ": relocation outside image " + Hex(r.target));
            r.target += base;
            if (r.kind == 8) {
                relocs.push_back({r.target, 0, base + uint64_t(r.addend), 0});
            } else if (r.kind == 16) {
                if (r.sym >= m.symbols.size()) throw Error("list index out of range");
                const auto& s = m.symbols[r.sym];
                if (!s.name.empty() || s.type != 3 || r.addend || !module_id) throw Error(filename + ": unsupported external TLS relocation");
                Put<uint64_t>(image, r.target, module_id);
            } else if (r.kind == 1 || r.kind == 6 || r.kind == 7) {
                if (r.sym >= m.symbols.size()) throw Error("list index out of range");
                const auto& s = m.symbols[r.sym];
                const auto& id = m.identities[r.sym];
                if (s.section) {
                    if (s.section == 0xfff1) Put<uint64_t>(image, r.target, s.value + uint64_t(r.addend));
                    else relocs.push_back({r.target, 0, base + s.value + uint64_t(r.addend), 0});
                } else if (!id && s.binding == 2) {
                    Put<uint64_t>(image, r.target, 0);   // weak undefined (module_start/stop)
                } else {
                    const uint64_t rk = s.type == 1 ? 2 : 1;
                    if ((rk == 1 && r.addend) || !(0 <= r.addend && r.addend < 4096)) throw Error(filename + ": unsupported import addend");
                    relocs.push_back({r.target, rk, imported(id), uint64_t(r.addend)});
                }
            } else {
                throw Error(filename + ": unsupported relocation type " + std::to_string(r.kind));
            }
        }
        for (size_t i = 0; i < m.symbols.size(); i++) {
            const auto& s = m.symbols[i];
            const auto& id = m.identities[i];
            if (s.section && (s.binding == 1 || s.binding == 2) && id && (s.type == 1 || s.type == 2)) {
                if (!Mapped(loads, s.value, std::max<uint64_t>(1, s.size))) throw Error(filename + ": export outside load segments");
                if (exports.count(*id)) throw Error(filename + ": ambiguous export");
                const Export e{base + s.value, uint64_t(s.type == 1 ? 2 : 1), filename};
                exports[*id] = e;
                by_nid[{id->nid, id->library}].push_back(e);
            }
        }
        fs_patched += PatchFsLoads(image, m.self.ph, base);
        const auto init = m.dyn.tags.find(12);
        table.push_back({filename, base, modsize, base + (init == m.dyn.tags.end() ? 0 : init->second),
                         tls ? base + tls->vaddr : 0, tls ? tls->memsz : 0, tls ? tls->filesz : 0, module_id});
        base = (base + modsize + 65535) & ~uint64_t(65535);
    }

    struct Binding { uint64_t index, address, kind; };
    std::vector<Binding> bindings;
    size_t unresolved = 0;
    for (const auto& id : identities.order) {
        const size_t index = identities.index[id];
        const Export* found = nullptr;
        if (id) {
            const auto it = exports.find(*id);
            if (it != exports.end()) found = &it->second;
            if (!found && id->library == "libSceLibcInternal") {
                const auto c = by_nid.find({id->nid, "libc"});
                if (c != by_nid.end() && c->second.size() == 1) found = &c->second[0];
            }
        }
        if (found) bindings.push_back({index, found->address, found->kind});
        else unresolved++;
    }

    const ProgramHeader* main_tls = nullptr;
    for (const auto& p : main.self.ph)
        if (p.type == 7) { main_tls = &p; break; }
    uint64_t tls_values[4] = {0, 0, 0, 0};
    if (main_tls) {
        tls_values[0] = main_tls->vaddr, tls_values[1] = main_tls->filesz, tls_values[2] = main_tls->memsz, tls_values[3] = main_tls->align;
        if (main_tls->filesz > main_tls->memsz || main_tls->memsz > 1024 * 1024 || main_tls->vaddr + main_tls->filesz > size)
            throw Error("unsupported eboot TLS layout");
    }
    const auto& procparam = FindPh(main.self, 0x61000001, "process parameter");

    LinkedImage linked;
    Bytes& f = linked.file;
    f.reserve(image.size() + (1u << 20));
    const char magic[8] = {'G', '3', 'P', 'R', 'O', 'B', 'E', '5'};
    f.insert(f.end(), magic, magic + 8);
    for (uint64_t v : {uint64_t(image.size()), entry, uint64_t(segments.size()), uint64_t(relocs.size()), uint64_t(names.size()), flags})
        Append(f, v);
    Append(f, procparam.vaddr);
    for (uint64_t v : tls_values) Append(f, v);
    Append(f, uint64_t(table.size()));
    for (const auto& t : table)
        for (uint64_t v : {t.base, t.size, t.init, t.tls_address, t.tls_memsz, t.tls_filesz, t.tls_module}) Append(f, v);
    Append(f, uint64_t(bindings.size()));
    for (const auto& b : bindings) Append(f, b.index), Append(f, b.address), Append(f, b.kind);
    for (const auto& s : segments) Append(f, s.address), Append(f, s.size), Append(f, s.flags);
    for (const auto& name : names) AppendName(f, name, "name too long");
    for (const auto& r : relocs) Append(f, r.target), Append(f, r.kind), Append(f, r.value), Append(f, r.addend);
    AppendBytes(f, image);
    linked.bindings = bindings.size(), linked.unresolved = unresolved, linked.fs_patched = fs_patched;
    if (log) {
        std::string summary;
        for (const auto& t : table) summary += (summary.empty() ? "" : ", ") + t.file + "@" + Hex(t.base);
        log("Linked modules: " + summary + "; " + std::to_string(bindings.size()) + " native bindings, " +
            std::to_string(unresolved) + " imports left to the host runtime, fs->gs patched=" + std::to_string(fs_patched));
    }
    return linked;
}

// ---- content_profile.py ----

Bytes ContentProfile(const GameView& view) {
    const auto sfo = ParseSfo(ReadFile(view.Find("sce_sys/param.sfo")));
    Bytes out = {'G', '3', 'C', 'O', 'N', 'T', '0', '1'};
    Append(out, uint32_t(3));                     // SKU full (a probe setting, not a license check)
    for (int i = 1; i <= 4; i++) {
        const auto it = sfo.find("USER_DEFINED_PARAM_" + std::to_string(i));
        uint32_t v = 0;
        if (it != sfo.end()) {
            if (!std::holds_alternative<uint32_t>(it->second)) throw Error("invalid user-defined parameter");
            v = std::get<uint32_t>(it->second);
        }
        Append(out, v);
    }
    return out;
}

std::string JsonString(const std::string& text) {
    std::string s = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') s += '\\', s += static_cast<char>(c);
        else if (c == '\n') s += "\\n";
        else if (c == '\r') s += "\\r";
        else if (c == '\t') s += "\\t";
        else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            s += buf;
        } else s += static_cast<char>(c);
    }
    return s + "\"";
}

} // namespace tlouprep
