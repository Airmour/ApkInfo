// ApkCore.cpp - dependency-free APK reader (ZIP + binary AXML + resources.arsc + WIC)
#include "ApkCore.h"

#include <wincodec.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

// Avoid depending on the Win10 SDK typedef for DPI_AWARENESS_CONTEXT.
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((void*)-4)
#endif

namespace apkcore {
namespace detail {

// ---------- little-endian readers ----------
inline uint16_t RD16(const uint8_t* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
inline uint32_t RD32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline uint64_t RD64(const uint8_t* p) { return (uint64_t)RD32(p) | ((uint64_t)RD32(p + 4) << 32); }

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------- minimal raw-DEFLATE inflate (public-domain "puff" algorithm) ----------
struct BitState {
    const uint8_t* in; size_t inlen; size_t incnt;
    uint32_t bitbuf; int bitcnt;
};

static int GetBits(BitState& s, int need) {
    while (s.bitcnt < need) {
        if (s.incnt >= s.inlen) return -1;
        s.bitbuf |= (uint32_t)s.in[s.incnt++] << s.bitcnt;
        s.bitcnt += 8;
    }
    int v = (int)(s.bitbuf & ((1u << need) - 1));
    s.bitbuf >>= need;
    s.bitcnt -= need;
    return v;
}

struct Huffman { uint16_t count[16]; uint16_t symbol[288]; };

static int BuildHuff(Huffman& h, const uint8_t* len, int n) {
    std::memset(&h, 0, sizeof(h));
    for (int i = 0; i < n; i++) h.count[len[i]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int l = 1; l <= 15; l++) {
        left <<= 1;
        left -= h.count[l];
        if (left < 0) return left;
    }
    uint16_t offs[16];
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h.count[l]);
    for (int i = 0; i < n; i++)
        if (len[i]) h.symbol[offs[len[i]]++] = (uint16_t)i;
    return left;
}

static int DecodeSym(BitState& s, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= 15; l++) {
        int b = GetBits(s, 1);
        if (b < 0) return b;
        code |= b;
        int count = h.count[l];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -10;
}

static const uint16_t LBASE[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint8_t  LEXT[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t DBASE[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t  DEXT[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static bool ReadDynamic(BitState& s, Huffman& lh, Huffman& dh) {
    static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    int a = GetBits(s, 5), b = GetBits(s, 5), c = GetBits(s, 4);
    if (a < 0 || b < 0 || c < 0) return false;
    int nlen = a + 257, ndist = b + 1, ncode = c + 4;
    if (nlen > 288 || ndist > 32) return false;
    uint8_t clens[19] = {};
    for (int i = 0; i < ncode; i++) {
        int v = GetBits(s, 3);
        if (v < 0) return false;
        clens[order[i]] = (uint8_t)v;
    }
    Huffman clh;
    BuildHuff(clh, clens, 19);
    uint8_t lens[288 + 32] = {};
    int idx = 0;
    while (idx < nlen + ndist) {
        int sym = DecodeSym(s, clh);
        if (sym < 0) return false;
        if (sym < 16) {
            lens[idx++] = (uint8_t)sym;
        } else {
            int len = 0, rep = 0, eb;
            if (sym == 16) {
                if (idx == 0) return false;
                len = lens[idx - 1];
                eb = GetBits(s, 2); if (eb < 0) return false; rep = 3 + eb;
            } else if (sym == 17) {
                eb = GetBits(s, 3); if (eb < 0) return false; rep = 3 + eb;
            } else {
                eb = GetBits(s, 7); if (eb < 0) return false; rep = 11 + eb;
            }
            if (idx + rep > nlen + ndist) return false;
            while (rep--) lens[idx++] = (uint8_t)len;
        }
    }
    if (lens[256] == 0) return false;
    BuildHuff(lh, lens, nlen);
    BuildHuff(dh, lens + nlen, ndist);
    return true;
}

static bool InflateRaw(const uint8_t* src, size_t srcLen, size_t expected, std::vector<uint8_t>& out) {
    if (expected > (512ull << 20)) return false;
    out.clear();
    out.reserve(expected ? expected : srcLen * 3);
    BitState s{ src, srcLen, 0, 0, 0 };
    for (;;) {
        int last = GetBits(s, 1); if (last < 0) return false;
        int type = GetBits(s, 2); if (type < 0) return false;
        if (type == 0) {
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.incnt + 4 > s.inlen) return false;
            uint32_t len = RD16(s.in + s.incnt); s.incnt += 2;
            uint32_t nlen = RD16(s.in + s.incnt); s.incnt += 2;
            if ((len ^ 0xffffu) != nlen) return false;
            if (len > s.inlen - s.incnt) return false;
            out.insert(out.end(), s.in + s.incnt, s.in + s.incnt + len);
            s.incnt += len;
            if (expected && out.size() > expected) return false;
        } else if (type == 1 || type == 2) {
            Huffman lh, dh;
            if (type == 1) {
                uint8_t fl[288], fd[32];
                for (int i = 0; i < 288; i++) fl[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
                for (int i = 0; i < 32; i++) fd[i] = 5;
                BuildHuff(lh, fl, 288);
                BuildHuff(dh, fd, 32);
            } else {
                if (!ReadDynamic(s, lh, dh)) return false;
            }
            for (;;) {
                int sym = DecodeSym(s, lh);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back((uint8_t)sym);
                    if (expected && out.size() > expected) return false;
                } else if (sym == 256) {
                    break;
                } else {
                    sym -= 257;
                    if (sym >= 29) return false;
                    int eb = GetBits(s, LEXT[sym]); if (eb < 0) return false;
                    int len = LBASE[sym] + eb;
                    int ds = DecodeSym(s, dh);
                    if (ds < 0 || ds >= 30) return false;
                    eb = GetBits(s, DEXT[ds]); if (eb < 0) return false;
                    int dist = DBASE[ds] + eb;
                    if (dist <= 0 || (size_t)dist > out.size()) return false;
                    for (int i = 0; i < len; i++) {
                        uint8_t v = out[out.size() - (size_t)dist];
                        out.push_back(v);
                        if (expected && out.size() > expected) return false;
                    }
                }
            }
        } else {
            return false;
        }
        if (last) break;
    }
    return expected == 0 || out.size() == expected;
}

// ---------- ZIP reader ----------
class ZipFile {
public:
    struct Entry {
        std::string name;
        uint16_t method = 0;
        uint16_t dosTime = 0, dosDate = 0;
        uint64_t csize = 0, usize = 0, localOff = 0;
    };

    ~ZipFile() { Close(); }

    bool Open(const std::wstring& path) {
        Close();
        h_ = CreateFileW(path.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER li;
        if (!GetFileSizeEx(h_, &li) || li.QuadPart < 22) { Close(); return false; }
        size_ = (uint64_t)li.QuadPart;

        uint64_t tailStart = size_ > 66000 ? size_ - 66000 : 0;
        size_t tlen = (size_t)(size_ - tailStart);
        std::vector<uint8_t> tail(tlen);
        if (!ReadAt(tailStart, tail.data(), tlen)) { Close(); return false; }

        size_t eocd = 0;
        bool found = false;
        uint64_t cdOff = 0, cdSize = 0;
        for (size_t i = tlen - 22;; --i) {
            if (tail[i] == 0x50 && tail[i + 1] == 0x4b && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
                eocd = i;
                cdSize = RD32(tail.data() + i + 12);
                cdOff = RD32(tail.data() + i + 16);
                found = true;
                break;
            }
            if (i == 0) break;
        }
        if (!found) { Close(); return false; }

        if (cdOff == 0xffffffffull || cdSize == 0xffffffffull) {
            if (eocd >= 20 && eocd + 20 <= tlen) {
                const uint8_t* loc = tail.data() + eocd - 20;
                if (RD32(loc) == 0x07064b50) {
                    uint64_t zoff = RD64(loc + 8);
                    uint8_t zh[56];
                    if (ReadAt(zoff, zh, sizeof(zh)) && RD32(zh) == 0x06064b50) {
                        cdSize = RD64(zh + 40);
                        cdOff = RD64(zh + 48);
                    }
                }
            }
        }
        if (cdOff == 0xffffffffull || cdSize == 0xffffffffull || cdSize > (1ull << 30)) { Close(); return false; }

        std::vector<uint8_t> cd((size_t)cdSize);
        if (!ReadAt(cdOff, cd.data(), cd.size())) { Close(); return false; }
        size_t p = 0;
        while (p + 46 <= cd.size() && RD32(cd.data() + p) == 0x02014b50) {
            uint16_t method = RD16(cd.data() + p + 10);
            uint16_t dtime = RD16(cd.data() + p + 12);
            uint16_t ddate = RD16(cd.data() + p + 14);
            uint32_t cs = RD32(cd.data() + p + 20);
            uint32_t us = RD32(cd.data() + p + 24);
            uint16_t nl = RD16(cd.data() + p + 28);
            uint16_t el = RD16(cd.data() + p + 30);
            uint16_t cl = RD16(cd.data() + p + 32);
            uint32_t lo = RD32(cd.data() + p + 42);
            if (p + 46u + nl + el + cl > cd.size()) break;
            Entry e;
            e.name.assign((const char*)cd.data() + p + 46, nl);
            e.method = method; e.dosTime = dtime; e.dosDate = ddate;
            e.csize = cs; e.usize = us; e.localOff = lo;
            if (cs == 0xffffffffu || us == 0xffffffffu || lo == 0xffffffffu) {
                const uint8_t* ex = cd.data() + p + 46 + nl;
                size_t exn = el;
                while (exn >= 4) {
                    uint16_t id = RD16(ex), sz = RD16(ex + 2);
                    if (exn < 4u + sz) break;
                    if (id == 1) {
                        size_t q = 4;
                        if (us == 0xffffffffu && q + 8 <= sz) { e.usize = RD64(ex + q); q += 8; }
                        if (cs == 0xffffffffu && q + 8 <= sz) { e.csize = RD64(ex + q); q += 8; }
                        if (lo == 0xffffffffu && q + 8 <= sz) { e.localOff = RD64(ex + q); q += 8; }
                    }
                    ex += 4 + sz; exn -= 4 + sz;
                }
            }
            entries_.push_back(e);
            p += 46u + nl + el + cl;
        }
        return !entries_.empty();
    }

    void Close() {
        if (h_ != INVALID_HANDLE_VALUE) { CloseHandle(h_); h_ = INVALID_HANDLE_VALUE; }
        entries_.clear();
        size_ = 0;
    }

    bool ReadAt(uint64_t off, void* buf, size_t len) const {
        if (h_ == INVALID_HANDLE_VALUE || len == 0) return false;
        if (off > size_ || (uint64_t)len > size_ - off) return false;
        OVERLAPPED ol{};
        ol.Offset = (DWORD)(off & 0xffffffffull);
        ol.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0;
        if (!ReadFile(h_, buf, (DWORD)len, &got, &ol)) return false;
        return got == len;
    }

    const Entry* Find(const std::string& name) const {
        for (const auto& e : entries_) if (e.name == name) return &e;
        return nullptr;
    }

    const std::vector<Entry>& Entries() const { return entries_; }

    bool ReadEntry(const Entry& e, std::vector<uint8_t>& out) const {
        if (e.csize > (512ull << 20)) return false;
        uint8_t lh[30];
        if (!ReadAt(e.localOff, lh, sizeof(lh)) || RD32(lh) != 0x04034b50) return false;
        uint16_t nl = RD16(lh + 26), el = RD16(lh + 28);
        uint64_t dataOff = e.localOff + 30u + nl + el;
        std::vector<uint8_t> comp((size_t)e.csize);
        if (!comp.empty() && !ReadAt(dataOff, comp.data(), comp.size())) return false;
        if (e.method == 0) { out = comp; return true; }
        if (e.method == 8) return InflateRaw(comp.data(), comp.size(), (size_t)e.usize, out);
        return false;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    uint64_t size_ = 0;
    std::vector<Entry> entries_;
};

// ---------- Android string pool ----------
class StringPool {
    std::vector<std::wstring> v_;
public:
    bool Parse(const uint8_t* c, size_t csz) {
        if (csz < 28) return false;
        uint16_t hs = RD16(c + 2);
        uint32_t sz = RD32(c + 4);
        if (sz > csz || hs < 28 || sz < hs) return false;
        uint32_t cnt = RD32(c + 8);
        uint32_t flags = RD32(c + 16);
        uint32_t ss = RD32(c + 20);
        if (cnt > 200000 || ss > sz || (size_t)hs + (size_t)cnt * 4 > sz) return false;
        bool utf8 = (flags & 0x100) != 0;
        const uint8_t* offs = c + hs;
        const uint8_t* data = c + ss;
        const uint8_t* end = c + sz;
        v_.clear();
        v_.reserve(cnt);
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t o = RD32(offs + (size_t)i * 4);
            if (o >= sz - ss) { v_.push_back(std::wstring()); continue; }
            const uint8_t* p = data + o;
            if (utf8) {
                auto rdlen = [&](uint32_t& out) -> bool {
                    if (p >= end) return false;
                    uint32_t x = *p++;
                    if (x & 0x80) {
                        if (p >= end) return false;
                        x = ((x & 0x7f) << 8) | *p++;
                    }
                    out = x;
                    return true;
                };
                uint32_t uc, bc;
                if (!rdlen(uc) || !rdlen(bc) || bc > (uint32_t)(end - p)) {
                    v_.push_back(std::wstring()); continue;
                }
                v_.push_back(Utf8ToWide(std::string((const char*)p, bc)));
            } else {
                if (p + 2 > end) { v_.push_back(std::wstring()); continue; }
                uint32_t len = RD16(p); p += 2;
                if (len & 0x8000) {
                    if (p + 2 > end) { v_.push_back(std::wstring()); continue; }
                    len = ((len & 0x7fff) << 16) | RD16(p); p += 2;
                }
                if (len > (uint32_t)((end - p) / 2)) { v_.push_back(std::wstring()); continue; }
                std::wstring ws;
                ws.reserve(len);
                for (uint32_t j = 0; j < len; j++) { ws.push_back((wchar_t)RD16(p)); p += 2; }
                v_.push_back(ws);
            }
        }
        return true;
    }
    const std::wstring* Get(uint32_t i) const { return i < v_.size() ? &v_[i] : nullptr; }
};

// ---------- binary XML walking ----------
struct XmlAttr {
    std::wstring tag, ns, name, raw;
    uint8_t dtype = 0;
    uint32_t data = 0;
};

static bool WalkXml(const std::vector<uint8_t>& xml, std::vector<XmlAttr>& attrs) {
    if (xml.size() < 8 || RD16(xml.data()) != 0x0003) return false;
    StringPool pool;
    bool hasPool = false;
    size_t p = RD16(xml.data() + 2);
    if (p < 8) p = 8;
    while (p + 8 <= xml.size()) {
        const uint8_t* c = xml.data() + p;
        uint16_t t = RD16(c), hs = RD16(c + 2);
        uint32_t sz = RD32(c + 4);
        if (sz < 8 || p + sz > xml.size()) break;
        if (t == 0x0001) {
            if (pool.Parse(c, sz)) hasPool = true;
        } else if (t == 0x0102 && hs >= 16 && hasPool) {
            const uint8_t* ext = c + hs;
            if (ext + 20 <= c + sz) {
                auto get = [&](uint32_t i) -> std::wstring {
                    const std::wstring* s = pool.Get(i);
                    return s ? *s : std::wstring();
                };
                std::wstring tag = get(RD32(ext + 4));
                uint16_t aStart = RD16(ext + 8), aSize = RD16(ext + 10), aCount = RD16(ext + 12);
                if (aSize >= 20) {
                    const uint8_t* a = ext + aStart;
                    for (uint16_t i = 0; i < aCount; i++) {
                        const uint8_t* ai = a + (size_t)i * aSize;
                        if (ai + 20 > c + sz) break;
                        XmlAttr x;
                        x.tag = tag;
                        uint32_t nsi = RD32(ai);
                        x.ns = nsi != 0xffffffffu ? get(nsi) : std::wstring();
                        x.name = get(RD32(ai + 4));
                        uint32_t raw = RD32(ai + 8);
                        x.raw = raw != 0xffffffffu ? get(raw) : std::wstring();
                        x.dtype = ai[15];
                        x.data = RD32(ai + 16);
                        if (x.dtype == 0x03) x.raw = get(x.data);
                        attrs.push_back(x);
                    }
                }
            }
        }
        p += sz;
    }
    return !attrs.empty();
}

struct AXmlResult {
    std::wstring package, versionName, label;
    uint32_t versionCode = 0, minSdk = 0, targetSdk = 0;
    uint32_t iconRef = 0, labelRef = 0;
    std::wstring launchActivity;
    std::vector<std::wstring> permissions;
    bool screenSmall = true, screenNormal = true, screenLarge = true, screenXlarge = true;
};

// Element-level event walker (keeps parent/child structure, unlike the flat WalkXml).
struct XmlEvent {
    bool end = false;
    std::wstring tag;
    std::vector<XmlAttr> attrs;
};

static bool WalkXmlEvents(const std::vector<uint8_t>& xml, std::vector<XmlEvent>& evs) {
    if (xml.size() < 8 || RD16(xml.data()) != 0x0003) return false;
    StringPool pool;
    bool hasPool = false;
    size_t p = RD16(xml.data() + 2);
    if (p < 8) p = 8;
    while (p + 8 <= xml.size()) {
        const uint8_t* c = xml.data() + p;
        uint16_t t = RD16(c), hs = RD16(c + 2);
        uint32_t sz = RD32(c + 4);
        if (sz < 8 || p + sz > xml.size()) break;
        if (t == 0x0001) {
            if (pool.Parse(c, sz)) hasPool = true;
        } else if ((t == 0x0102 || t == 0x0103) && hs >= 16 && hasPool) {
            const uint8_t* ext = c + hs;
            auto get = [&](uint32_t i) -> std::wstring {
                const std::wstring* s = pool.Get(i);
                return s ? *s : std::wstring();
            };
            if (t == 0x0102) {
                if (ext + 20 <= c + sz) {
                    XmlEvent ev;
                    ev.end = false;
                    ev.tag = get(RD32(ext + 4));
                    uint16_t aStart = RD16(ext + 8), aSize = RD16(ext + 10), aCount = RD16(ext + 12);
                    if (aSize >= 20) {
                        const uint8_t* a = ext + aStart;
                        for (uint16_t i = 0; i < aCount; i++) {
                            const uint8_t* ai = a + (size_t)i * aSize;
                            if (ai + 20 > c + sz) break;
                            XmlAttr x;
                            x.tag = ev.tag;
                            uint32_t nsi = RD32(ai);
                            x.ns = nsi != 0xffffffffu ? get(nsi) : std::wstring();
                            x.name = get(RD32(ai + 4));
                            uint32_t raw = RD32(ai + 8);
                            x.raw = raw != 0xffffffffu ? get(raw) : std::wstring();
                            x.dtype = ai[15];
                            x.data = RD32(ai + 16);
                            if (x.dtype == 0x03) x.raw = get(x.data);
                            ev.attrs.push_back(x);
                        }
                    }
                    evs.push_back(std::move(ev));
                }
            } else if (ext + 8 <= c + sz) {
                XmlEvent ev;
                ev.end = true;
                ev.tag = get(RD32(ext + 4));
                evs.push_back(std::move(ev));
            }
        }
        p += sz;
    }
    return !evs.empty();
}

static std::wstring ResolveComponent(const std::wstring& pkg, const std::wstring& name) {
    if (name.empty()) return name;
    if (name[0] == L'.') return pkg + name;
    if (name.find(L'.') == std::wstring::npos) return pkg + L"." + name;
    return name;
}

static bool ParseManifest(const std::vector<uint8_t>& xml, AXmlResult& r) {
    std::vector<XmlEvent> evs;
    if (!WalkXmlEvents(xml, evs)) return false;
    auto androidNs = [](const XmlAttr& a) {
        return a.ns == L"http://schemas.android.com/apk/res/android";
    };
    std::vector<std::wstring> stack;
    std::wstring curActivity;
    bool inIntentFilter = false, ifMain = false, ifLauncher = false;
    for (const auto& ev : evs) {
        if (ev.end) {
            if (ev.tag == L"intent-filter" && inIntentFilter) {
                if (ifMain && ifLauncher && !curActivity.empty() && r.launchActivity.empty())
                    r.launchActivity = ResolveComponent(r.package, curActivity);
                inIntentFilter = false; ifMain = false; ifLauncher = false;
            } else if (ev.tag == L"activity" || ev.tag == L"activity-alias") {
                curActivity.clear();
            }
            if (!stack.empty() && stack.back() == ev.tag) stack.pop_back();
            continue;
        }
        std::wstring parent = stack.empty() ? std::wstring() : stack.back();
        if (ev.tag == L"manifest") {
            for (const auto& a : ev.attrs) {
                bool android = androidNs(a);
                if (a.name == L"package" && !a.raw.empty()) r.package = a.raw;
                else if (android && a.name == L"versionName" && !a.raw.empty()) r.versionName = a.raw;
                else if (android && a.name == L"versionCode") r.versionCode = a.dtype >= 0x10 ? a.data : (uint32_t)wcstoul(a.raw.c_str(), nullptr, 10);
            }
        } else if (ev.tag == L"application" && parent == L"manifest") {
            for (const auto& a : ev.attrs) {
                bool android = androidNs(a);
                if (!android) continue;
                if (a.name == L"icon" && a.dtype == 0x01) r.iconRef = a.data;
                else if (a.name == L"label") {
                    if (a.dtype == 0x03) r.label = a.raw;
                    else if (a.dtype == 0x01) r.labelRef = a.data;
                    else if (!a.raw.empty()) r.label = a.raw;
                }
            }
        } else if (ev.tag == L"uses-sdk") {
            for (const auto& a : ev.attrs) {
                if (!androidNs(a)) continue;
                if (a.name == L"minSdkVersion") r.minSdk = a.dtype >= 0x10 ? a.data : (uint32_t)wcstoul(a.raw.c_str(), nullptr, 10);
                else if (a.name == L"targetSdkVersion") r.targetSdk = a.dtype >= 0x10 ? a.data : (uint32_t)wcstoul(a.raw.c_str(), nullptr, 10);
            }
        } else if (ev.tag == L"uses-permission") {
            for (const auto& a : ev.attrs)
                if (androidNs(a) && a.name == L"name" && !a.raw.empty())
                    r.permissions.push_back(a.raw);
        } else if (ev.tag == L"supports-screens") {
            for (const auto& a : ev.attrs) {
                if (!androidNs(a)) continue;
                bool val = a.dtype == 0x12 || a.dtype == 0x10 ? (a.data != 0) : (a.raw == L"true");
                if (a.name == L"smallScreens") r.screenSmall = val;
                else if (a.name == L"normalScreens") r.screenNormal = val;
                else if (a.name == L"largeScreens") r.screenLarge = val;
                else if (a.name == L"xlargeScreens") r.screenXlarge = val;
            }
        } else if ((ev.tag == L"activity" || ev.tag == L"activity-alias") && parent == L"application") {
            curActivity.clear(); inIntentFilter = false; ifMain = false; ifLauncher = false;
            for (const auto& a : ev.attrs)
                if (androidNs(a) && a.name == L"name" && !a.raw.empty()) curActivity = a.raw;
        } else if (ev.tag == L"intent-filter" && (parent == L"activity" || parent == L"activity-alias")) {
            inIntentFilter = true; ifMain = false; ifLauncher = false;
        } else if (ev.tag == L"action" && parent == L"intent-filter" && inIntentFilter) {
            for (const auto& a : ev.attrs)
                if (androidNs(a) && a.name == L"name" && a.raw == L"android.intent.action.MAIN") ifMain = true;
        } else if (ev.tag == L"category" && parent == L"intent-filter" && inIntentFilter) {
            for (const auto& a : ev.attrs)
                if (androidNs(a) && a.name == L"name" && a.raw == L"android.intent.category.LAUNCHER") ifLauncher = true;
        }
        stack.push_back(ev.tag);
    }
    return !r.package.empty() || r.iconRef != 0;
}

// ---------- resources.arsc ----------
struct ResVal {
    std::wstring str;
    std::wstring locale;   // "" = default, else e.g. "zh_CN"
    uint8_t dtype = 0;
    uint32_t data = 0;
    int density = 0;
};

static std::wstring LocaleFromConfig(const uint8_t* cfg) {
    uint8_t l0 = cfg[8], l1 = cfg[9], c0 = cfg[10], c1 = cfg[11];
    std::wstring out;
    if (l0 & 0x80) {
        wchar_t a = (wchar_t)(((l0 & 0x7c) >> 2) + 'a');
        wchar_t b = (wchar_t)((((l0 & 0x03) << 3) | ((l1 & 0xe0) >> 5)) + 'a');
        wchar_t c = (wchar_t)((l1 & 0x1f) + 'a');
        out.push_back(a); out.push_back(b); out.push_back(c);
    } else if (l0 && l1 && l0 != '-') {
        out.push_back((wchar_t)l0); out.push_back((wchar_t)l1);
    }
    if (!out.empty() && c0 && c1 && !(c0 & 0x80)) {
        out.push_back(L'_'); out.push_back((wchar_t)c0); out.push_back((wchar_t)c1);
    }
    return out;
}

// Raw config locale bytes the way aapt prints them: non-ASCII bytes shown as U+FFFD, default as "--_--".
static std::wstring RawLocaleToken(const uint8_t* cfg) {
    uint8_t l0 = cfg[8], l1 = cfg[9], c0 = cfg[10], c1 = cfg[11];
    auto ch = [](uint8_t b) -> wchar_t { return b < 0x80 ? (wchar_t)b : (wchar_t)0xFFFD; };
    if (!l0 && !l1) return L"--_--";
    std::wstring out;
    out.push_back(ch(l0)); out.push_back(ch(l1));
    if (c0 || c1) { out.push_back(L'_'); out.push_back(ch(c0)); out.push_back(ch(c1)); }
    return out;
}

class ResTable {
    StringPool global_;
    std::unordered_map<uint32_t, std::vector<ResVal>> vals_;
    std::vector<std::wstring> locales_;
    std::vector<std::wstring> aaptLocales_;
public:
    bool Parse(const std::vector<uint8_t>& b) {
        if (b.size() < 12 || RD16(b.data()) != 0x0002) return false;
        size_t p = RD16(b.data() + 2);
        if (p < 12) p = 12;
        while (p + 8 <= b.size()) {
            const uint8_t* c = b.data() + p;
            uint16_t t = RD16(c), hs = RD16(c + 2);
            uint32_t sz = RD32(c + 4);
            if (sz < 8 || p + sz > b.size()) break;
            if (t == 0x0001) {
                global_.Parse(c, sz);
            } else if (t == 0x0200 && hs >= 288) {
                uint32_t pkgId = RD32(c + 8);
                uint32_t kOff = RD32(c + 276);
                StringPool keys;
                if (kOff && kOff < sz && kOff + 28 <= sz) {
                    uint32_t ksz = RD32(c + kOff + 4);
                    if (ksz <= sz - kOff) keys.Parse(c + kOff, ksz);
                }
                (void)keys;
                size_t q = hs;
                while (q + 20 <= sz) {
                    const uint8_t* tc = c + q;
                    uint16_t tt = RD16(tc), ths = RD16(tc + 2);
                    uint32_t tsz = RD32(tc + 4);
                    if (tsz < 20 || q + tsz > sz) break;
                    if (tt == 0x0201 && ths >= 36) {
                        uint8_t tid = tc[8];
                        uint8_t tflags = tc[9];
                        uint32_t ec = RD32(tc + 12);
                        uint32_t es = RD32(tc + 16);
                        int density = RD16(tc + 34); // config.density: type header(20) + config offset 14
                        std::wstring loc = LocaleFromConfig(tc + 20);
                        bool packed3 = (tc[20 + 8] & 0x80) != 0; // 3-letter packed language: skip from locale combo
                        {
                            std::wstring tok = RawLocaleToken(tc + 20);
                            bool seenTok = false;
                            for (const auto& l : aaptLocales_) if (l == tok) { seenTok = true; break; }
                            if (!seenTok) aaptLocales_.push_back(tok);
                        }
                        // flags: 0x01 = sparse {idx, offset/4} table, 0x02 = 16-bit offset/4 table, else 32-bit offsets
                        bool sparse = (tflags & 0x01) != 0;
                        bool off16 = !sparse && (tflags & 0x02) != 0;
                        size_t owidth = sparse ? 4 : (off16 ? 2 : 4);
                        const uint8_t* offs = tc + ths;
                        const uint8_t* base = tc + es;
                        if (ec <= 200000 && es <= tsz && (size_t)ths + (size_t)ec * owidth <= tsz) {
                            bool any = false;
                            for (uint32_t i = 0; i < ec; i++) {
                                uint32_t idx = i;
                                const uint8_t* e = nullptr;
                                if (sparse) {
                                    idx = RD16(offs + (size_t)i * 4);
                                    e = base + (size_t)RD16(offs + (size_t)i * 4 + 2) * 4;
                                } else if (off16) {
                                    uint16_t o = RD16(offs + (size_t)i * 2);
                                    if (o == 0xffff) continue;
                                    e = base + (size_t)o * 4;
                                } else {
                                    uint32_t o = RD32(offs + (size_t)i * 4);
                                    if (o == 0xffffffff) continue;
                                    e = base + o;
                                }
                                if (e < tc || e + 8 > tc + tsz) continue;
                                uint16_t esz = RD16(e), eflags = RD16(e + 2);
                                if (eflags & 0x0001) continue; // complex entry
                                uint8_t dt;
                                uint32_t data;
                                if (eflags & 0x0008) {
                                    // compact entry: dataType in high byte of flags, data inline
                                    dt = (uint8_t)(eflags >> 8);
                                    data = RD32(e + 4);
                                } else {
                                    if (esz < 8 || e + esz + 8 > tc + tsz) continue;
                                    const uint8_t* vp = e + esz;
                                    dt = vp[3];
                                    data = RD32(vp + 4);
                                }
                                ResVal rv;
                                rv.dtype = dt; rv.data = data; rv.density = density;
                                rv.locale = loc;
                                if (dt == 0x03) {
                                    const std::wstring* sv = global_.Get(data);
                                    if (sv) rv.str = *sv;
                                }
                                uint32_t resid = (pkgId << 24) | ((uint32_t)tid << 16) | idx;
                                vals_[resid].push_back(rv);
                                any = true;
                            }
                            if (any && !packed3) {
                                std::wstring key = loc.empty() ? L"--" : loc;
                                bool seen = false;
                                for (const auto& l : locales_) if (l == key) { seen = true; break; }
                                if (!seen) locales_.push_back(key);
                            }
                        }
                    }
                    q += tsz;
                }
            }
            p += sz;
        }
        return !vals_.empty();
    }

    bool Get(uint32_t resid, ResVal& best) const {
        auto it = vals_.find(resid);
        if (it == vals_.end() || it->second.empty()) return false;
        best = it->second.front();
        for (const auto& v : it->second)
            if (v.density > best.density) best = v;
        return true;
    }

    bool GetForLocale(uint32_t resid, const std::wstring& locale, ResVal& best) const {
        auto it = vals_.find(resid);
        if (it == vals_.end() || it->second.empty()) return false;
        const ResVal* pick = nullptr;
        auto scan = [&](const std::wstring& want) {
            for (const auto& v : it->second)
                if (v.locale == want && (!pick || v.density > pick->density)) pick = &v;
        };
        scan(locale);
        if (!pick && !locale.empty()) {
            size_t us = locale.find(L'_');
            if (us != std::wstring::npos) scan(locale.substr(0, us));
        }
        if (!pick && !locale.empty()) scan(L"");
        if (!pick) return false;
        best = *pick;
        return true;
    }

    const std::vector<ResVal>* GetAll(uint32_t resid) const {
        auto it = vals_.find(resid);
        return it == vals_.end() ? nullptr : &it->second;
    }

    const std::vector<std::wstring>& Locales() const { return locales_; }
    const std::vector<std::wstring>& AaptLocales() const { return aaptLocales_; }
};

// ---------- helpers ----------
static int DensityRank(const std::string& s) {
    std::string l = s;
    for (auto& ch : l) ch = (char)std::tolower((unsigned char)ch);
    struct { const char* k; int v; } tab[] = {
        { "xxxhdpi", 640 }, { "xxhdpi", 480 }, { "xhdpi", 320 }, { "hdpi", 240 },
        { "mdpi", 160 }, { "ldpi", 120 }, { "nodpi", 900 }, { "anydpi", 10 }
    };
    for (const auto& x : tab) if (l.find(x.k) != std::string::npos) return x.v;
    return 0;
}

static bool EndsWithCI(const std::string& s, const char* suffix) {
    size_t n = std::strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower((unsigned char)s[s.size() - n + i]) != std::tolower((unsigned char)suffix[i])) return false;
    return true;
}

static const ZipFile::Entry* FindFallbackIcon(const ZipFile& z, const std::string& hintBase) {
    const ZipFile::Entry* best = nullptr;
    int bestRank = -1;
    for (const auto& e : z.Entries()) {
        const std::string& n = e.name;
        if (n.compare(0, 4, "res/") != 0) continue;
        if (!(EndsWithCI(n, ".png") || EndsWithCI(n, ".webp") || EndsWithCI(n, ".jpg") || EndsWithCI(n, ".jpeg"))) continue;
        if (!hintBase.empty() && n.find(hintBase) == std::string::npos) continue;
        bool plausible = n.find("ic_launcher") != std::string::npos ||
                         n.find("ic_app") != std::string::npos ||
                         n.find("app_icon") != std::string::npos ||
                         n.find("icon") != std::string::npos;
        if (!plausible) continue;
        int rank = DensityRank(n);
        if (rank > bestRank) { bestRank = rank; best = &e; }
    }
    return best;
}

// ---------- image helpers ----------
static bool DecodeWic(const std::vector<uint8_t>& bytes, int w, int h, RasterImage& out) {
    if (bytes.empty() || w <= 0 || h <= 0) return false;
    IWICImagingFactory* f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;
    do {
        if (FAILED(f->CreateStream(&st))) break;
        if (FAILED(st->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), (DWORD)bytes.size()))) break;
        if (FAILED(f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnLoad, &dec))) break;
        if (FAILED(dec->GetFrame(0, &frame))) break;
        UINT sw = 0, sh = 0;
        if (FAILED(frame->GetSize(&sw, &sh)) || !sw || !sh) break;
        double sc = std::min((double)w / sw, (double)h / sh);
        int tw = std::max(1, (int)(sw * sc + 0.5));
        int th = std::max(1, (int)(sh * sc + 0.5));
        if (FAILED(f->CreateBitmapScaler(&scaler))) break;
        if (FAILED(scaler->Initialize(frame, (UINT)tw, (UINT)th, WICBitmapInterpolationModeFant))) break;
        if (FAILED(f->CreateFormatConverter(&conv))) break;
        if (FAILED(conv->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) break;
        out.width = tw; out.height = th;
        out.bgra.assign((size_t)tw * th * 4, 0);
        ok = SUCCEEDED(conv->CopyPixels(nullptr, (UINT)tw * 4, (UINT)out.bgra.size(), out.bgra.data()));
    } while (false);
    SafeRelease(conv); SafeRelease(scaler); SafeRelease(frame); SafeRelease(dec); SafeRelease(st); SafeRelease(f);
    return ok;
}

static void ResizeImage(const RasterImage& src, int w, int h, RasterImage& dst) {
    dst.width = w; dst.height = h;
    dst.bgra.assign((size_t)w * h * 4, 0);
    if (src.width <= 0 || src.height <= 0 || w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        double sy = (double)(y + 0.5) * src.height / h - 0.5;
        int y0 = (int)std::floor(sy), y1 = std::min(src.height - 1, y0 + 1);
        double fy = sy - y0;
        if (y0 < 0) { y0 = 0; y1 = 0; fy = 0; }
        for (int x = 0; x < w; x++) {
            double sx = (double)(x + 0.5) * src.width / w - 0.5;
            int x0 = (int)std::floor(sx), x1 = std::min(src.width - 1, x0 + 1);
            double fx = sx - x0;
            if (x0 < 0) { x0 = 0; x1 = 0; fx = 0; }
            const uint8_t* p00 = &src.bgra[((size_t)y0 * src.width + x0) * 4];
            const uint8_t* p10 = &src.bgra[((size_t)y0 * src.width + x1) * 4];
            const uint8_t* p01 = &src.bgra[((size_t)y1 * src.width + x0) * 4];
            const uint8_t* p11 = &src.bgra[((size_t)y1 * src.width + x1) * 4];
            uint8_t* d = &dst.bgra[((size_t)y * w + x) * 4];
            for (int c = 0; c < 4; c++) {
                double a = p00[c] * (1 - fx) + p10[c] * fx;
                double b = p01[c] * (1 - fx) + p11[c] * fx;
                d[c] = (uint8_t)std::max(0.0, std::min(255.0, a * (1 - fy) + b * fy + 0.5));
            }
        }
    }
}

static void AlphaOver(RasterImage& dst, const RasterImage& src, int ox, int oy) {
    for (int y = 0; y < src.height; y++) {
        int dy = y + oy;
        if (dy < 0 || dy >= dst.height) continue;
        for (int x = 0; x < src.width; x++) {
            int dx = x + ox;
            if (dx < 0 || dx >= dst.width) continue;
            const uint8_t* s = &src.bgra[((size_t)y * src.width + x) * 4];
            uint8_t* d = &dst.bgra[((size_t)dy * dst.width + dx) * 4];
            double sa = s[3] / 255.0;
            double da = d[3] / 255.0;
            double oa = sa + da * (1 - sa);
            for (int c = 0; c < 3; c++)
                d[c] = (uint8_t)std::max(0.0, std::min(255.0, s[c] + d[c] * (1 - sa) + 0.5));
            d[3] = (uint8_t)std::max(0.0, std::min(255.0, oa * 255.0 + 0.5));
        }
    }
}

static void ApplyRoundMask(RasterImage& img) {
    if (img.width <= 0 || img.height <= 0) return;
    double half = (double)std::min(img.width, img.height) / 2.0;
    double r = half * 0.22;
    double cx = (double)img.width / 2.0, cy = (double)img.height / 2.0;
    for (int y = 0; y < img.height; y++) {
        for (int x = 0; x < img.width; x++) {
            double dx = std::abs(x + 0.5 - cx) - (half - r);
            double dy = std::abs(y + 0.5 - cy) - (half - r);
            double sd = std::sqrt(std::max(0.0, dx) * std::max(0.0, dx) +
                                  std::max(0.0, dy) * std::max(0.0, dy)) +
                        std::min(std::max(dx, dy), 0.0) - r;
            double cov = std::max(0.0, std::min(1.0, 0.5 - sd));
            uint8_t* d = &img.bgra[((size_t)y * img.width + x) * 4];
            d[0] = (uint8_t)(d[0] * cov + 0.5);
            d[1] = (uint8_t)(d[1] * cov + 0.5);
            d[2] = (uint8_t)(d[2] * cov + 0.5);
            d[3] = (uint8_t)(d[3] * cov + 0.5);
        }
    }
}

static bool LoadDrawable(ZipFile& z, ResTable& rt, uint32_t ref, int size, RasterImage& out, int depth);

static bool DecodeAdaptive(ZipFile& z, ResTable& rt, const std::vector<uint8_t>& xml,
                           int size, RasterImage& out, int depth) {
    if (depth > 3) return false;
    std::vector<XmlAttr> attrs;
    if (!WalkXml(xml, attrs)) return false;
    uint32_t bg = 0, fg = 0;
    for (const auto& a : attrs) {
        if (a.name != L"drawable") continue;
        if (a.tag == L"background") bg = a.data;
        else if (a.tag == L"foreground") fg = a.data;
    }
    if (!fg) return false;
    RasterImage back, front;
    if (!LoadDrawable(z, rt, bg, size, back, depth + 1)) {
        back.width = back.height = size;
        back.bgra.assign((size_t)size * size * 4, 0);
    }
    if (!LoadDrawable(z, rt, fg, size, front, depth + 1)) return false;
    out = back;
    int fs = std::max(1, (int)(size * 0.66));
    RasterImage fsImg;
    ResizeImage(front, fs, fs, fsImg);
    AlphaOver(out, fsImg, (size - fs) / 2, (size - fs) / 2);
    ApplyRoundMask(out);
    return true;
}

static bool LoadDrawable(ZipFile& z, ResTable& rt, uint32_t ref, int size, RasterImage& out, int depth) {
    if (!ref || depth > 3) return false;
    ResVal rv;
    if (!rt.Get(ref, rv)) return false;
    bool isColor = (rv.dtype >= 0x10 && rv.dtype <= 0x12) ||
                   (rv.dtype >= 0x1c && rv.dtype <= 0x1f);
    if (isColor) {
        uint32_t c = rv.data;
        uint8_t a = (uint8_t)((c >> 24) & 0xff), r = (uint8_t)((c >> 16) & 0xff);
        uint8_t g = (uint8_t)((c >> 8) & 0xff), b = (uint8_t)(c & 0xff);
        out.width = out.height = size;
        out.bgra.assign((size_t)size * size * 4, 0);
        for (size_t i = 0; i < out.bgra.size(); i += 4) {
            out.bgra[i] = (uint8_t)(b * a / 255);
            out.bgra[i + 1] = (uint8_t)(g * a / 255);
            out.bgra[i + 2] = (uint8_t)(r * a / 255);
            out.bgra[i + 3] = a;
        }
        return true;
    }
    if (rv.str.empty()) return false;
    std::string entry;
    int need = WideCharToMultiByte(CP_UTF8, 0, rv.str.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (need > 0) {
        entry.assign((size_t)need, '\0');
        WideCharToMultiByte(CP_UTF8, 0, rv.str.c_str(), -1, &entry[0], need, nullptr, nullptr);
        entry.resize((size_t)need - 1);
    }
    if (entry.empty()) return false;
    const ZipFile::Entry* ze = z.Find(entry);
    if (!ze) {
        std::string base = entry.substr(entry.find_last_of('/') == std::string::npos ? 0 : entry.find_last_of('/') + 1);
        ze = FindFallbackIcon(z, base);
    }
    if (!ze) return false;
    std::vector<uint8_t> bytes;
    if (!z.ReadEntry(*ze, bytes)) return false;
    if (EndsWithCI(ze->name, ".xml")) return DecodeAdaptive(z, rt, bytes, size, out, depth + 1);
    return DecodeWic(bytes, size, size, out);
}

struct IconPlan {
    std::string entry;
    uint32_t iconRef = 0;
    ResTable table;
};

static bool BuildIconPlan(const std::wstring& path, IconPlan& plan) {
    ZipFile z;
    if (!z.Open(path)) return false;
    const ZipFile::Entry* mf = z.Find("AndroidManifest.xml");
    if (!mf) return false;
    std::vector<uint8_t> mb;
    if (!z.ReadEntry(*mf, mb)) return false;
    AXmlResult ax;
    ParseManifest(mb, ax);
    plan.iconRef = ax.iconRef;
    const ZipFile::Entry* ar = z.Find("resources.arsc");
    if (ar) {
        std::vector<uint8_t> ab;
        if (z.ReadEntry(*ar, ab)) plan.table.Parse(ab);
    }
    if (plan.iconRef) {
        ResVal rv;
        if (plan.table.Get(plan.iconRef, rv) && !rv.str.empty()) {
            int need = WideCharToMultiByte(CP_UTF8, 0, rv.str.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (need > 0) {
                plan.entry.assign((size_t)need, '\0');
                WideCharToMultiByte(CP_UTF8, 0, rv.str.c_str(), -1, &plan.entry[0], need, nullptr, nullptr);
                plan.entry.resize((size_t)need - 1);
            }
        }
    }
    if (plan.entry.empty() || !z.Find(plan.entry)) {
        const ZipFile::Entry* fb = FindFallbackIcon(z, std::string());
        if (fb) plan.entry = fb->name;
    }
    return !plan.entry.empty();
}

} // namespace detail

// ---------- public API ----------
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    s.resize((size_t)n - 1);
    return s;
}

static std::wstring FormatDosTime(uint16_t date, uint16_t tm) {
    int year = ((date >> 9) & 0x7f) + 1980;
    int mon = (date >> 5) & 0x0f;
    int day = date & 0x1f;
    int hour = (tm >> 11) & 0x1f;
    int minute = (tm >> 5) & 0x3f;
    int sec = (tm & 0x1f) * 2;
    wchar_t buf[96];
    swprintf(buf, 96, L"%d年%d月%d日%d时%d分%d秒", year, mon, day, hour, minute, sec);
    return buf;
}

static std::wstring JoinQuoted(const std::vector<std::wstring>& items) {
    std::wstring s;
    for (size_t i = 0; i < items.size(); i++) {
        if (i) s += L" ";
        s += L'\''; s += items[i]; s += L'\'';
    }
    return s;
}

std::wstring ApkInfo::LabelForLocale(const std::wstring& locale) const {
    if (!locale.empty()) {
        for (const auto& kv : labels)
            if (kv.first == locale) return kv.second;
        size_t us = locale.find(L'_');
        if (us != std::wstring::npos) {
            std::wstring lang = locale.substr(0, us);
            for (const auto& kv : labels)
                if (kv.first == lang) return kv.second;
        }
    }
    for (const auto& kv : labels)
        if (kv.first.empty() && !kv.second.empty()) return kv.second;
    return label;
}

bool ReadApkInfo(const std::wstring& apkPath, ApkInfo& out) {
    out = ApkInfo();
    out.path = apkPath;
    detail::ZipFile z;
    if (!z.Open(apkPath)) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(apkPath.c_str(), GetFileExInfoStandard, &fad)) {
        out.fileSize = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        out.writeTime = fad.ftLastWriteTime;
    }
    const auto* mf = z.Find("AndroidManifest.xml");
    if (!mf) return false;
    if (mf->dosDate || mf->dosTime) out.buildTime = FormatDosTime(mf->dosDate, mf->dosTime);
    std::vector<uint8_t> mb;
    if (!z.ReadEntry(*mf, mb)) return false;
    detail::AXmlResult ax;
    detail::ParseManifest(mb, ax);
    out.package = ax.package;
    out.versionName = ax.versionName;
    out.versionCode = ax.versionCode;
    out.minSdk = ax.minSdk;
    out.targetSdk = ax.targetSdk;
    out.label = ax.label;
    out.permissions = ax.permissions;
    out.launchActivity = ax.launchActivity;
    {
        std::vector<std::wstring> sc;
        if (ax.screenSmall) sc.push_back(L"small");
        if (ax.screenNormal) sc.push_back(L"normal");
        if (ax.screenLarge) sc.push_back(L"large");
        if (ax.screenXlarge) sc.push_back(L"xlarge");
        out.screens = JoinQuoted(sc);
    }
    for (const auto& e : z.Entries()) {
        const std::string& n = e.name;
        if (n.size() > 4 && n.compare(0, 4, "lib/") == 0) {
            size_t sl = n.find('/', 4);
            if (sl != std::string::npos && sl > 4) {
                std::wstring abi = Utf8ToWide(n.substr(4, sl - 4));
                bool seen = false;
                for (const auto& x : out.abis) if (x == abi) { seen = true; break; }
                if (!seen) out.abis.push_back(abi);
                size_t bn = n.find_last_of('/');
                out.nativeLibs.push_back(Utf8ToWide(n.substr(bn + 1)));
            }
        } else if (n.find('/') == std::string::npos) {
            out.nativeLibs.push_back(Utf8ToWide(n));
        }
    }
    std::sort(out.abis.begin(), out.abis.end());

    detail::ResTable rt;
    const auto* ar = z.Find("resources.arsc");
    if (ar) {
        std::vector<uint8_t> ab;
        if (z.ReadEntry(*ar, ab)) rt.Parse(ab);
    }
    out.locales = rt.Locales();
    out.aaptLocales = rt.AaptLocales();
    if (ax.iconRef) {
        detail::ResVal rv;
        if (rt.Get(ax.iconRef, rv) && !rv.str.empty()) out.iconEntry = rv.str;
    }
    if (ax.labelRef) {
        if (const auto* all = rt.GetAll(ax.labelRef)) {
            for (const auto& rv : *all) {
                if (rv.dtype != 0x03 || rv.str.empty()) continue;
                bool seen = false;
                for (const auto& kv : out.labels)
                    if (kv.first == rv.locale) { seen = true; break; }
                if (!seen) out.labels.push_back({ rv.locale, rv.str });
            }
        }
        if (out.label.empty()) {
            detail::ResVal lv;
            if (rt.GetForLocale(ax.labelRef, L"", lv) && !lv.str.empty()) out.label = lv.str;
        }
    }
    if (out.label.empty()) {
        for (const auto& kv : out.labels)
            if (kv.first.empty() && !kv.second.empty()) { out.label = kv.second; break; }
    }
    if (out.iconEntry.empty()) {
        const auto* fb = detail::FindFallbackIcon(z, std::string());
        if (fb) out.iconEntry = Utf8ToWide(fb->name);
    }
    return !out.package.empty() || !out.iconEntry.empty();
}

std::wstring ComputeFileMd5(const std::wstring& apkPath,
                            void (*progress)(int pct, void* ctx), void* ctx) {
    HANDLE h = CreateFileW(apkPath.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::wstring();
    LARGE_INTEGER li{};
    GetFileSizeEx(h, &li);
    std::wstring result;
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) == 0) {
        DWORD objLen = 0, hashLen = 0, cb = 0;
        BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof(objLen), &cb, 0);
        BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen, sizeof(hashLen), &cb, 0);
        std::vector<uint8_t> obj(objLen), digest(hashLen);
        BCRYPT_HASH_HANDLE hash = nullptr;
        if (objLen && hashLen &&
            BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) == 0) {
            std::vector<uint8_t> buf(1 << 20);
            uint64_t done = 0;
            int lastPct = -1;
            bool ok = true;
            for (;;) {
                DWORD got = 0;
                if (!ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr)) { ok = false; break; }
                if (got == 0) break;
                if (BCryptHashData(hash, buf.data(), got, 0) != 0) { ok = false; break; }
                done += got;
                if (progress && li.QuadPart > 0) {
                    int pct = (int)(done * 100 / (uint64_t)li.QuadPart);
                    if (pct != lastPct) { lastPct = pct; progress(pct, ctx); }
                }
            }
            if (ok && BCryptFinishHash(hash, digest.data(), hashLen, 0) == 0) {
                static const wchar_t* hex = L"0123456789ABCDEF";
                result.reserve((size_t)hashLen * 2);
                for (DWORD i = 0; i < hashLen; i++) {
                    result.push_back(hex[digest[i] >> 4]);
                    result.push_back(hex[digest[i] & 15]);
                }
            }
            BCryptDestroyHash(hash);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    CloseHandle(h);
    return result;
}

static std::wstring BytesToHexUpper(const BYTE* p, size_t n) {
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::wstring s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) {
        s.push_back(hex[p[i] >> 4]);
        s.push_back(hex[p[i] & 15]);
    }
    return s;
}

static std::wstring CertNameToWStr(PCCERT_CONTEXT cert, bool issuer) {
    CERT_NAME_BLOB nb = issuer ? cert->pCertInfo->Issuer : cert->pCertInfo->Subject;
    DWORD n = CertNameToStrW(cert->dwCertEncodingType, &nb, CERT_X500_NAME_STR, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring s((size_t)n, L'\0');
    CertNameToStrW(cert->dwCertEncodingType, &nb, CERT_X500_NAME_STR, &s[0], n);
    if (!s.empty() && s.back() == L'\0') s.pop_back();
    // keytool prints the most specific RDN first; reverse the simple "K=V, K=V" list.
    std::vector<std::wstring> parts;
    size_t start = 0;
    bool ok = true;
    while (start <= s.size()) {
        size_t sep = s.find(L", ", start);
        std::wstring tok = s.substr(start, sep == std::wstring::npos ? std::wstring::npos : sep - start);
        if (tok.find(L'=') == std::wstring::npos) { ok = false; break; }
        parts.push_back(tok);
        if (sep == std::wstring::npos) break;
        start = sep + 2;
    }
    if (!ok || parts.size() <= 1) return s;
    std::wstring out;
    for (size_t i = parts.size(); i-- > 0;) {
        if (!out.empty()) out += L", ";
        out += parts[i];
    }
    return out;
}

static std::wstring CertHashHex(PCCERT_CONTEXT cert, ALG_ID alg) {
    DWORD n = 0;
    if (!CryptHashCertificate(0, alg, 0, cert->pbCertEncoded, cert->cbCertEncoded, nullptr, &n) || !n)
        return std::wstring();
    std::vector<BYTE> h(n);
    if (!CryptHashCertificate(0, alg, 0, cert->pbCertEncoded, cert->cbCertEncoded, h.data(), &n))
        return std::wstring();
    return BytesToHexUpper(h.data(), n);
}

static std::wstring FileTimeToLocalStr(const FILETIME& utc) {
    FILETIME loc{};
    SYSTEMTIME st{};
    FileTimeToLocalFileTime(&utc, &loc);
    FileTimeToSystemTime(&loc, &st);
    wchar_t buf[64];
    swprintf(buf, 64, L"%04d-%02d-%02d %02d:%02d:%02d",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

bool ReadApkSignature(const std::wstring& apkPath, ApkSignatureInfo& out) {
    out = ApkSignatureInfo();
    detail::ZipFile z;
    if (!z.Open(apkPath)) return false;
    const detail::ZipFile::Entry* sigEntry = nullptr;
    for (const auto& e : z.Entries()) {
        if (e.name.compare(0, 9, "META-INF/") != 0) continue;
        std::string base = e.name.substr(e.name.find_last_of('/') + 1);
        std::string up = base;
        for (auto& ch : up) ch = (char)toupper((unsigned char)ch);
        bool sig = (up.size() > 4 && up.compare(up.size() - 4, 4, ".RSA") == 0) ||
                   (up.size() > 4 && up.compare(up.size() - 4, 4, ".DSA") == 0) ||
                   (up.size() > 3 && up.compare(up.size() - 3, 3, ".EC") == 0);
        if (sig) { sigEntry = &e; break; }
    }
    if (!sigEntry) return false;
    out.present = true;
    std::vector<uint8_t> bytes;
    if (!z.ReadEntry(*sigEntry, bytes) || bytes.empty()) return true;
    CRYPT_DATA_BLOB blob{ (DWORD)bytes.size(), bytes.data() };
    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    DWORD enc = 0, ct = 0, fmt = 0;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_BLOB, &blob,
            CERT_QUERY_CONTENT_FLAG_ALL, CERT_QUERY_FORMAT_FLAG_BINARY, 0,
            &enc, &ct, &fmt, &store, &msg, nullptr) || !store) {
        if (msg) CryptMsgClose(msg);
        if (store) CertCloseStore(store, 0);
        return true;
    }
    PCCERT_CONTEXT cert = nullptr;
    if (msg) {
        DWORD size = 0;
        if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &size) && size > 0) {
            std::vector<BYTE> buf(size);
            if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, buf.data(), &size)) {
                auto* si = (CMSG_SIGNER_INFO*)buf.data();
                CERT_INFO ci{};
                ci.Issuer = si->Issuer;
                ci.SerialNumber = si->SerialNumber;
                cert = CertFindCertificateInStore(store,
                    X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0,
                    CERT_FIND_SUBJECT_CERT, &ci, nullptr);
            }
        }
    }
    if (!cert) cert = CertEnumCertificatesInStore(store, nullptr);
    if (cert) {
        out.owner = CertNameToWStr(cert, false);
        out.issuer = CertNameToWStr(cert, true);
        out.md5 = CertHashHex(cert, CALG_MD5);
        out.sha1 = CertHashHex(cert, CALG_SHA1);
        out.sha256 = CertHashHex(cert, CALG_SHA_256);
        const auto& sn = cert->pCertInfo->SerialNumber;
        std::vector<BYTE> be(sn.pbData, sn.pbData + sn.cbData);
        std::reverse(be.begin(), be.end());
        size_t k = 0;
        while (k + 1 < be.size() && be[k] == 0) k++;
        if (!be.empty()) out.serial = BytesToHexUpper(be.data() + k, be.size() - k);
        out.validity = L"从 " + FileTimeToLocalStr(cert->pCertInfo->NotBefore) +
                       L" 到 " + FileTimeToLocalStr(cert->pCertInfo->NotAfter);
        CertFreeCertificateContext(cert);
    }
    if (msg) CryptMsgClose(msg);
    CertCloseStore(store, 0);
    return true;
}

static void EnsureDirTree(const std::wstring& dir) {
    if (dir.empty()) return;
    std::wstring cur;
    for (size_t i = 0; i < dir.size(); i++) {
        wchar_t c = dir[i];
        cur.push_back(c);
        if ((c == L'\\' || c == L'/') && cur.size() > 3 && cur[cur.size() - 2] != L':')
            CreateDirectoryW(cur.c_str(), nullptr);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

bool ExtractApkZip(const std::wstring& apkPath, const std::wstring& outDir, int* extractedCount) {
    if (extractedCount) *extractedCount = 0;
    if (outDir.empty()) return false;
    detail::ZipFile z;
    if (!z.Open(apkPath)) return false;
    EnsureDirTree(outDir);
    int count = 0;
    for (const auto& e : z.Entries()) {
        if (e.name.empty() || e.name.back() == '/') continue;
        std::wstring rel = Utf8ToWide(e.name);
        if (rel.empty() || rel.find(L':') != std::wstring::npos) continue;
        std::wstring full = outDir;
        if (full.back() != L'\\' && full.back() != L'/') full.push_back(L'\\');
        bool bad = false;
        size_t start = 0;
        for (;;) {
            size_t slash = rel.find_first_of(L"\\/", start);
            std::wstring seg = rel.substr(start, slash == std::wstring::npos ? std::wstring::npos : slash - start);
            if (seg == L"..") { bad = true; break; }
            if (!seg.empty()) {
                full += seg;
                if (slash != std::wstring::npos) full.push_back(L'\\');
            }
            if (slash == std::wstring::npos) break;
            start = slash + 1;
        }
        if (bad) continue;
        size_t slash = full.find_last_of(L"\\/");
        if (slash != std::wstring::npos) EnsureDirTree(full.substr(0, slash));
        std::vector<uint8_t> bytes;
        if (!z.ReadEntry(e, bytes)) continue;
        HANDLE h = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD wr = 0;
        if (!bytes.empty()) WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wr, nullptr);
        CloseHandle(h);
        count++;
    }
    if (extractedCount) *extractedCount = count;
    return true;
}

static std::mutex g_cacheMu;
static std::unordered_map<std::wstring, RasterImage> g_cache;

void ClearCache() {
    std::lock_guard<std::mutex> lk(g_cacheMu);
    g_cache.clear();
}

bool ExtractLauncherIcon(const std::wstring& apkPath, int requestedSize,
                         RasterImage& out, std::wstring* usedEntry) {
    if (requestedSize < 16) requestedSize = 16;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    uint64_t sz = 0;
    FILETIME ft{};
    if (GetFileAttributesExW(apkPath.c_str(), GetFileExInfoStandard, &fad)) {
        sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        ft = fad.ftLastWriteTime;
    }
    wchar_t buf[64];
    swprintf(buf, 64, L"|%llu|%llu|%d", (unsigned long long)sz,
             (unsigned long long)(((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime), requestedSize);
    std::wstring key = apkPath + buf;
    {
        std::lock_guard<std::mutex> lk(g_cacheMu);
        auto it = g_cache.find(key);
        if (it != g_cache.end()) {
            out = it->second;
            if (usedEntry) *usedEntry = L"(cached)";
            return true;
        }
    }

    detail::IconPlan plan;
    if (!detail::BuildIconPlan(apkPath, plan)) return false;

    detail::ZipFile z;
    if (!z.Open(apkPath)) return false;
    const auto* ze = z.Find(plan.entry);
    if (!ze) return false;
    std::vector<uint8_t> bytes;
    if (!z.ReadEntry(*ze, bytes)) return false;

    RasterImage img;
    bool ok = false;
    if (detail::EndsWithCI(ze->name, ".xml"))
        ok = detail::DecodeAdaptive(z, plan.table, bytes, requestedSize, img, 0);
    if (!ok) ok = detail::DecodeWic(bytes, requestedSize, requestedSize, img);
    if (!ok) return false;

    if (usedEntry) *usedEntry = Utf8ToWide(plan.entry);
    {
        std::lock_guard<std::mutex> lk(g_cacheMu);
        g_cache[key] = img;
    }
    out = img;
    return true;
}

HBITMAP CreateBitmapFromImage(const RasterImage& img) {
    if (img.width <= 0 || img.height <= 0 || img.bgra.empty()) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = img.width;
    bi.bmiHeader.biHeight = -img.height; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hb = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hb && bits) std::memcpy(bits, img.bgra.data(), img.bgra.size());
    return hb;
}

void DeleteBitmap(HBITMAP hb) { if (hb) DeleteObject(hb); }

HICON CreateIconFromImage(const RasterImage& img) {
    if (img.width <= 0 || img.height <= 0) return nullptr;
    HBITMAP color = CreateBitmapFromImage(img);
    if (!color) return nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP mask = CreateCompatibleBitmap(dc, img.width, img.height);
    HDC mdc = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mdc, mask);
    BitBlt(mdc, 0, 0, img.width, img.height, mdc, 0, 0, BLACKNESS);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    ReleaseDC(nullptr, dc);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.xHotspot = 0; ii.yHotspot = 0;
    ii.hbmColor = color;
    ii.hbmMask = mask;
    HICON h = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return h;
}

unsigned GetWindowDpi(HWND hwnd) {
    HMODULE u = GetModuleHandleW(L"user32.dll");
    if (u) {
        auto p = (UINT(WINAPI*)(HWND))GetProcAddress(u, "GetDpiForWindow");
        if (p) {
            UINT d = p(hwnd);
            if (d >= 96) return d;
        }
    }
    HDC dc = GetDC(hwnd);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(hwnd, dc);
    return (unsigned)dpi;
}

float GetDpiScale(HWND hwnd) { return (float)GetWindowDpi(hwnd) / 96.0f; }

bool EnableDpiAwarenessPerMonitorV2() {
    HMODULE u = LoadLibraryW(L"user32.dll");
    if (u) {
        auto p = (BOOL(WINAPI*)(void*))GetProcAddress(u, "SetProcessDpiAwarenessContext");
        if (p && p(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return true;
    }
    HMODULE sh = LoadLibraryW(L"shcore.dll");
    if (sh) {
        auto p = (HRESULT(WINAPI*)(int))GetProcAddress(sh, "SetProcessDpiAwareness");
        if (p) { p(2); return true; } // PROCESS_PER_MONITOR_DPI_AWARE = 2
    }
    return false;
}

} // namespace apkcore
