// Offline TotK progress.sav editor core (pure C++, no NAPI dependency).
//
// Format (TotK 1.4.3): header magic 0x01020304, version, offset of the data area; 8-byte entries (MurmurHash3
// x86_32(key), value) start at 0x20; an entry with hash 0 starts a new type section (its value is the type).
// Scalars keep their value in the entry; arrays keep the file offset of a u32 count followed by the elements
// (4 bytes for Int/Enum arrays, 64 bytes zero padded for S64Arr strings).
//
// Field names and editing rules are ported from FurkanAnc/totk-launcher (MIT), launcher/core.py; durability table
// from its launcher/achievement_data.json (MIT). Writing uses a fresh file + rename, never an in-place overwrite
// (backup copies can share the inode through hard links in the TotK save layout).
#pragma once

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
// Host-test shims only (MSVC): the OHOS build below uses the POSIX declarations directly.
#include <fcntl.h>
#include <io.h>
#include <process.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define open _open
#define write _write
#define close _close
#define unlink _unlink
#define fsync _commit
#define chmod _chmod
#define getpid _getpid
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace totk_save {

constexpr int T_BOOL = 0;
constexpr int T_INT = 2;
constexpr int T_INT_ARR = 3;
constexpr int T_FLOAT = 4;
constexpr int T_ENUM_ARR = 7;
constexpr int T_S64_ARR = 17;
constexpr int T_UINT = 20;
constexpr uint64_t kMaxSaveBytes = 64ull * 1024 * 1024;

inline uint32_t Rotl32(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }

// MurmurHash3 x86_32, seed 0. TotK hashes UTF-8 names of save keys with it.
inline uint32_t Murmur3(const char *s, size_t n) {
    const uint32_t c1 = 0xcc9e2d51u, c2 = 0x1b873593u;
    uint32_t h = 0;
    size_t nb = n & ~size_t(3);
    for (size_t i = 0; i < nb; i += 4) {
        uint32_t k = (uint32_t)(uint8_t)s[i] | ((uint32_t)(uint8_t)s[i + 1] << 8) |
                     ((uint32_t)(uint8_t)s[i + 2] << 16) | ((uint32_t)(uint8_t)s[i + 3] << 24);
        k *= c1;
        k = Rotl32(k, 15);
        k *= c2;
        h ^= k;
        h = Rotl32(h, 13);
        h = h * 5u + 0xe6546b64u;
    }
    uint32_t k = 0;
    switch (n & 3) {
        case 3: k ^= (uint32_t)(uint8_t)s[nb + 2] << 16; [[fallthrough]];
        case 2: k ^= (uint32_t)(uint8_t)s[nb + 1] << 8; [[fallthrough]];
        case 1:
            k ^= (uint32_t)(uint8_t)s[nb];
            k *= c1;
            k = Rotl32(k, 15);
            k *= c2;
            h ^= k;
            break;
        default: break;
    }
    h ^= (uint32_t)n;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}
inline uint32_t Hash(const char *s) { return Murmur3(s, std::strlen(s)); }
inline uint32_t Hash(const std::string &s) { return Murmur3(s.data(), s.size()); }

struct DurabilityEntry {
    const char *name;
    int max_life;
};
inline const DurabilityEntry *DurabilityTable(size_t *count) {
    static const DurabilityEntry table[] = {
#include "save_durability.inc"
    };
    if (count) *count = sizeof(table) / sizeof(table[0]);
    return table;
}
inline int MaxDurability(const std::string &name) {
    size_t n = 0;
    const DurabilityEntry *t = DurabilityTable(&n);
    for (size_t i = 0; i < n; i++)
        if (name == t[i].name) return t[i].max_life;
    return 70;  // same fallback as totk-launcher for gear missing from the table
}

struct FieldInfo {
    std::string key;
    std::string group;  // "player", "slot", "item"
    bool is_float = false;
    double value = 0;
    double min_value = 0;
    double max_value = 0;
    double step = 1;
    bool editable = true;
    std::string note;
};

struct InspectResult {
    bool ok = false;
    std::string error;
    uint64_t size = 0;
    int worn = 0;
    std::vector<FieldInfo> fields;
};

struct ApplyResult {
    bool ok = false;
    std::string error;
    int changes = 0;   // stored entries changed (a pouch slot may have several array elements)
    int fields = 0;    // form fields whose value changed
    int repaired = 0;  // gear pieces refilled by "repair"
};

struct Entry {
    int type = -1;
    uint32_t off = 0;  // entry offset; its scalar value / array pointer is at off + 4
};

class SaveFile {
public:
    std::vector<uint8_t> data;
    std::unordered_map<uint32_t, Entry> ent;

    bool Parse(std::string *err = nullptr) {
        ent.clear();
        if (data.size() < 0x20) return Fail(err, "file too small");
        if (U32(0) != 0x01020304u) return Fail(err, "bad magic (not a TotK progress.sav)");
        uint32_t end = U32(8);
        if (end < 0x20 || end > data.size() || (end - 0x20) % 8 != 0) return Fail(err, "bad data area offset");
        int type = -1;
        for (uint32_t o = 0x20; o + 8 <= end; o += 8) {
            uint32_t h = U32(o), v = U32(o + 4);
            if (h == 0) {
                type = (int)v;
                continue;
            }
            Entry e;
            e.type = type;
            e.off = o;
            ent[h] = e;
        }
        return true;
    }

    static bool Fail(std::string *err, const char *msg) {
        if (err) *err = msg;
        return false;
    }

    uint32_t U32(size_t o) const {
        return (uint32_t)data[o] | ((uint32_t)data[o + 1] << 8) | ((uint32_t)data[o + 2] << 16) |
               ((uint32_t)data[o + 3] << 24);
    }
    int32_t I32(size_t o) const { return (int32_t)U32(o); }
    float F32(size_t o) const {
        uint32_t u = U32(o);
        float f;
        std::memcpy(&f, &u, sizeof f);
        return f;
    }
    void W32(size_t o, uint32_t v) {
        data[o] = (uint8_t)(v & 0xff);
        data[o + 1] = (uint8_t)((v >> 8) & 0xff);
        data[o + 2] = (uint8_t)((v >> 16) & 0xff);
        data[o + 3] = (uint8_t)((v >> 24) & 0xff);
    }
    void WInt(size_t o, int32_t v) { W32(o, (uint32_t)v); }
    void WFloat(size_t o, float f) {
        uint32_t u;
        std::memcpy(&u, &f, sizeof u);
        W32(o, u);
    }

    const Entry *FindHash(uint32_t hash) const {
        auto it = ent.find(hash);
        return it == ent.end() ? nullptr : &it->second;
    }
    const Entry *Find(const char *name) const { return FindHash(Hash(name)); }
    bool Has(const char *name) const { return Find(name) != nullptr; }
    bool HasHash(uint32_t hash) const { return FindHash(hash) != nullptr; }

    bool GetInt(const char *name, int expected_type, int32_t *out) const {
        const Entry *e = Find(name);
        if (!e || e->type != expected_type || (size_t)e->off + 8 > data.size()) return false;
        *out = I32((size_t)e->off + 4);
        return true;
    }
    bool GetUInt(const char *name, uint32_t *out) const {
        const Entry *e = Find(name);
        if (!e || e->type != T_UINT || (size_t)e->off + 8 > data.size()) return false;
        *out = U32((size_t)e->off + 4);
        return true;
    }
    bool GetFloat(const char *name, float *out) const {
        const Entry *e = Find(name);
        if (!e || e->type != T_FLOAT || (size_t)e->off + 8 > data.size()) return false;
        *out = F32((size_t)e->off + 4);
        return true;
    }
    bool SetInt(const char *name, int expected_type, int32_t v) {
        const Entry *e = Find(name);
        if (!e || e->type != expected_type || (size_t)e->off + 8 > data.size()) return false;
        WInt((size_t)e->off + 4, v);
        return true;
    }
    bool SetFloat(const char *name, float v) {
        const Entry *e = Find(name);
        if (!e || e->type != T_FLOAT || (size_t)e->off + 8 > data.size()) return false;
        WFloat((size_t)e->off + 4, v);
        return true;
    }

    // Array helper: start points at the first element, count is the number of elements. Integer arrays accept
    // IntArr and EnumArr; string arrays accept S64Arr (64 bytes per element).
    bool ArrayHash(uint32_t hash, bool strings, size_t *start, uint32_t *count) const {
        const Entry *e = FindHash(hash);
        if (!e) return false;
        if (strings) {
            if (e->type != T_S64_ARR) return false;
        } else if (e->type != T_INT_ARR && e->type != T_ENUM_ARR) {
            return false;
        }
        if ((size_t)e->off + 8 > data.size()) return false;
        uint32_t ptr = U32((size_t)e->off + 4);
        if ((size_t)ptr + 4 > data.size()) return false;
        uint32_t n = U32(ptr);
        size_t width = strings ? 64 : 4;
        if ((uint64_t)n > (data.size() - ptr - 4) / width) return false;
        *start = (size_t)ptr + 4;
        *count = n;
        return true;
    }
    bool Array(const char *name, bool strings, size_t *start, uint32_t *count) const {
        return ArrayHash(Hash(name), strings, start, count);
    }
    bool IntArray(const char *name, size_t *start, uint32_t *count) const {
        return Array(name, false, start, count);
    }
    bool StringArray(const char *name, size_t *start, uint32_t *count) const {
        return Array(name, true, start, count);
    }
    bool IntArrayHash(uint32_t hash, size_t *start, uint32_t *count) const {
        return ArrayHash(hash, false, start, count);
    }
    bool StringArrayHash(uint32_t hash, size_t *start, uint32_t *count) const {
        return ArrayHash(hash, true, start, count);
    }
    std::string StringAt(size_t start, uint32_t i) const {
        const char *p = (const char *)data.data() + start + (size_t)i * 64;
        size_t n = 0;
        while (n < 64 && p[n]) n++;
        return std::string(p, n);
    }
    void WriteStringAt(size_t start, uint32_t i, const std::string &s) {
        size_t o = start + (size_t)i * 64;
        std::memset(data.data() + o, 0, 64);
        size_t n = std::min<size_t>(s.size(), 63);
        if (n) std::memcpy(data.data() + o, s.data(), n);
    }
    void WriteIntAt(size_t start, uint32_t i, int32_t v) { WInt(start + (size_t)i * 4, v); }

    bool WornGear(std::vector<std::pair<std::string, std::pair<uint32_t, int>>> *out = nullptr) const {
        static const uint32_t kDurUp = Hash("DurabilityUp");
        static const uint32_t kDurUpPlus = Hash("DurabilityUpPlus");
        bool any = false;
        struct Item {
            const char *pouch;
        };
        const Item gear[] = {{"Weapon"}, {"Bow"}, {"Shield"}};
        for (const Item &g : gear) {
            std::string base = std::string("Pouch.") + g.pouch + ".Content.";
            size_t ns = 0, ls = 0, ks = 0, es = 0;
            uint32_t nn = 0, ln = 0, kn = 0, en = 0;
            std::string name_key = base + "Name", life_key = base + "Life", kind_key = base + "Effect.Type",
                        extra_key = base + "Effect.Value";
            if (!StringArray(name_key.c_str(), &ns, &nn) || !IntArray(life_key.c_str(), &ls, &ln)) continue;
            bool has_kinds = IntArray(kind_key.c_str(), &ks, &kn);
            bool has_extra = IntArray(extra_key.c_str(), &es, &en);
            for (uint32_t i = 0; i < nn && i < ln; i++) {
                std::string name = StringAt(ns, i);
                if (name.empty()) continue;
                int32_t life = I32(ls + (size_t)i * 4);
                if (life < 0) continue;
                int top = MaxDurability(name);
                if (has_kinds && i < kn && has_extra && i < en) {
                    uint32_t kind = U32(ks + (size_t)i * 4);
                    int32_t extra = I32(es + (size_t)i * 4);
                    if ((kind == kDurUp || kind == kDurUpPlus) && extra > 0 && extra < 10000) top += extra;
                }
                if (life < top) {
                    any = true;
                    if (out) out->push_back(std::make_pair(std::string(g.pouch), std::make_pair(i, top)));
                }
            }
        }
        return any;
    }
};

// ---- Path helpers -----------------------------------------------------------------------------------------------
inline bool ReadWholeFile(const std::string &path, std::vector<uint8_t> *out, std::string *err) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        if (err) *err = std::string("cannot stat: ") + std::strerror(errno);
        return false;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > kMaxSaveBytes) {
        if (err) *err = "file too large";
        return false;
    }
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (err) *err = std::string("cannot open: ") + std::strerror(errno);
        return false;
    }
    out->resize((size_t)st.st_size);
    size_t got = out->empty() ? 0 : std::fread(out->data(), 1, out->size(), f);
    std::fclose(f);
    if (got != out->size()) {
        if (err) *err = "short read";
        return false;
    }
    return true;
}

// Writes a fresh file next to the save, fsyncs, keeps the original mode and atomically renames it over the target.
inline bool WriteAtomic(const std::string &path, const std::vector<uint8_t> &data, std::string *err) {
    struct stat st;
    int mode = 0644;
    if (stat(path.c_str(), &st) == 0) mode = (int)(st.st_mode & 07777);
    std::string tmp = path + ".tmp." + std::to_string((long)getpid());
    #ifdef _WIN32
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | _O_BINARY, mode);
#else
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
#endif
    if (fd < 0) {
        if (err) *err = std::string("cannot create temp file: ") + std::strerror(errno);
        return false;
    }
    size_t off = 0;
    while (off < data.size()) {
        long long n = (long long)write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (err) *err = std::string("write failed: ") + std::strerror(errno);
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        off += (size_t)n;
    }
    fsync(fd);
    close(fd);
    chmod(tmp.c_str(), mode);
    #ifdef _WIN32
    if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (err) *err = "rename failed";
        unlink(tmp.c_str());
        return false;
    }
#else
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        if (err) *err = std::string("rename failed: ") + std::strerror(errno);
        unlink(tmp.c_str());
        return false;
    }
#endif
    return true;
}

// ---- Field definitions ------------------------------------------------------------------------------------------
struct ScalarDef {
    const char *key;
    const char *name;
    int type;
    double unit;
    double max_value;
    double min_value;  // 0 for currencies, 1 for hearts/stamina/battery (same rule as totk-launcher)
    double step;
    bool is_float;
};
inline const ScalarDef *ScalarDefs(size_t *n) {
    static const ScalarDef defs[] = {
        {"rupee", "PlayerStatus.CurrentRupee", T_INT, 1, 999999, 0, 1, false},
        {"hearts", "PlayerStatus.MaxLife", T_INT, 4, 40, 1, 1, false},
        {"stamina", "PlayerStatus.MaxStamina", T_FLOAT, 1000, 3, 1, 0.2, true},
        {"battery", "PlayerStatus.MaxEnergy", T_FLOAT, 1000, 8, 1, 1, true},
        {"poe", "PlayerStatus.CurrentMamo", T_INT, 1, 99999, 0, 1, false},
        {"pony", "HorseInnMemberPoint", T_INT, 1, 9999, 0, 1, false},
    };
    *n = sizeof(defs) / sizeof(defs[0]);
    return defs;
}

struct SlotDef {
    const char *key;
    const char *pouch;
    int max_value;
};
inline const SlotDef *SlotDefs(size_t *n) {
    static const SlotDef defs[] = {
        {"slots_weapon", "Weapon", 20},
        {"slots_bow", "Bow", 14},
        {"slots_shield", "Shield", 20},
    };
    *n = sizeof(defs) / sizeof(defs[0]);
    return defs;
}

struct ItemDef {
    const char *key;
    const char *item;
};
inline const ItemDef *ItemDefs(size_t *n) {
    static const ItemDef defs[] = {
        {"zonaite", "Item_Ore_L"},         {"zonaite_l", "Item_Ore_M"},
        {"charge", "Energy_Material_01"},  {"charge_l", "Energy_Material_03"},
        {"arrow", "NormalArrow"},          {"bombflower", "BombFruit"},
    };
    *n = sizeof(defs) / sizeof(defs[0]);
    return defs;
}

// Finds an owned material/key item by actor name in the pouches that can hold stackable items.
inline bool FindItem(const SaveFile &sf, const std::string &item, std::string *pouch_out, uint32_t *index_out) {
    static const char *kPouches[] = {"Material", "Arrow", "KeyItem", "SpecialParts"};
    for (const char *pouch : kPouches) {
        std::string key = std::string("Pouch.") + pouch + ".Content.Name";
        size_t start = 0;
        uint32_t n = 0;
        if (!sf.StringArray(key.c_str(), &start, &n)) continue;
        for (uint32_t i = 0; i < n; i++) {
            if (sf.StringAt(start, i) == item) {
                *pouch_out = pouch;
                *index_out = i;
                return true;
            }
        }
    }
    return false;
}

inline uint32_t ItemCountHash(const std::string &pouch) {
    // SpecialParts stores its stock under an unnamed hash in TotK 1.4.3 (same workaround as the reference editor);
    // the six items edited here never live there, so the named key is used for every pouch.
    (void)pouch;
    return 0;
}

inline bool FindItemStock(const SaveFile &sf, const std::string &pouch, size_t *start, uint32_t *count) {
    if (pouch == "SpecialParts") {
        const Entry *e = sf.ent.count(0x60d16ab0u) ? &sf.ent.at(0x60d16ab0u) : nullptr;
        if (!e || (size_t)e->off + 8 > sf.data.size()) return false;
        uint32_t ptr = sf.U32((size_t)e->off + 4);
        if ((size_t)ptr + 4 > sf.data.size()) return false;
        uint32_t n = sf.U32(ptr);
        if ((uint64_t)n > (sf.data.size() - ptr - 4) / 4) return false;
        *start = (size_t)ptr + 4;
        *count = n;
        return true;
    }
    std::string key = "Pouch." + pouch + ".Content.StockNum";
    return sf.IntArray(key.c_str(), start, count);
}

inline InspectResult InspectBytes(const std::vector<uint8_t> &bytes) {
    InspectResult r;
    SaveFile sf;
    sf.data = bytes;
    if (!sf.Parse(&r.error)) return r;
    r.ok = true;
    r.size = sf.data.size();

    size_t nd = 0;
    const ScalarDef *defs = ScalarDefs(&nd);
    for (size_t i = 0; i < nd; i++) {
        const ScalarDef &d = defs[i];
        FieldInfo f;
        f.key = d.key;
        f.group = "player";
        f.is_float = d.is_float;
        f.min_value = d.min_value;
        f.max_value = d.max_value;
        f.step = d.step;
        bool found = false;
        double raw = 0;
        if (d.is_float) {
            float v = 0;
            if (sf.GetFloat(d.name, &v)) {
                found = true;
                raw = v;
            }
        } else {
            int32_t v = 0;
            if (sf.GetInt(d.name, d.type, &v)) {
                found = true;
                raw = v;
            }
        }
        if (found) {
            f.value = (double)raw / d.unit;
            if (f.value < f.min_value) f.min_value = f.value;  // never force-growth; show the real current value
        } else {
            f.editable = false;
            f.note = "key not found in this save";
        }
        r.fields.push_back(f);
    }

    size_t nslots = 0;
    const SlotDef *slots = SlotDefs(&nslots);
    for (size_t i = 0; i < nslots; i++) {
        const SlotDef &d = slots[i];
        std::string key = std::string("Pouch.") + d.pouch + ".ValidNum";
        size_t start = 0;
        uint32_t n = 0;
        if (!sf.IntArray(key.c_str(), &start, &n) || n == 0) continue;
        int32_t cur = 0;
        for (uint32_t k = 0; k < n; k++) cur = std::max(cur, sf.I32(start + (size_t)k * 4));
        FieldInfo f;
        f.key = d.key;
        f.group = "slot";
        f.value = cur;
        f.min_value = cur;
        f.max_value = d.max_value;
        f.step = 1;
        f.note = std::string("up to ") + std::to_string(d.max_value);
        r.fields.push_back(f);
    }

    size_t nitems = 0;
    const ItemDef *items = ItemDefs(&nitems);
    for (size_t i = 0; i < nitems; i++) {
        std::string pouch;
        uint32_t idx = 0;
        if (!FindItem(sf, items[i].item, &pouch, &idx)) continue;
        size_t start = 0;
        uint32_t n = 0;
        if (!FindItemStock(sf, pouch, &start, &n) || idx >= n) continue;
        FieldInfo f;
        f.key = items[i].key;
        f.group = "item";
        f.value = sf.I32(start + (size_t)idx * 4);
        f.min_value = 1;
        f.max_value = 999;
        f.step = 1;
        f.note = pouch;
        r.fields.push_back(f);
    }

    std::vector<std::pair<std::string, std::pair<uint32_t, int>>> worn;
    sf.WornGear(&worn);
    r.worn = (int)worn.size();
    return r;
}

inline InspectResult InspectPath(const std::string &path) {
    InspectResult r;
    std::vector<uint8_t> bytes;
    if (!ReadWholeFile(path, &bytes, &r.error)) return r;
    return InspectBytes(bytes);
}

inline double ClampD(double v, double lo, double hi) {
    if (!std::isfinite(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// Applies the base player/slot/item fields and optional durability repair to an already parsed save.
inline bool ApplyEdits(SaveFile &sf, const std::map<std::string, double> &values, bool repair, ApplyResult &res) {
    auto note_changed = [&](bool field_changed) {
        if (field_changed) res.fields++;
    };

    size_t nd = 0;
    const ScalarDef *defs = ScalarDefs(&nd);
    for (size_t i = 0; i < nd; i++) {
        const ScalarDef &d = defs[i];
        auto it = values.find(d.key);
        if (it == values.end()) continue;
        double v = ClampD(it->second, d.min_value, d.max_value);
        bool did = false;
        if (d.is_float) {
            float old = 0;
            if (!sf.GetFloat(d.name, &old)) continue;
            float nv = (float)(v * d.unit);
            uint32_t ob = 0, nb = 0;
            std::memcpy(&ob, &old, 4);
            std::memcpy(&nb, &nv, 4);
            if (ob != nb) {
                sf.SetFloat(d.name, nv);
                res.changes++;
                did = true;
            }
        } else {
            int32_t old = 0;
            if (!sf.GetInt(d.name, d.type, &old)) continue;
            int32_t nv = (int32_t)std::llround(v * d.unit);
            if (old != nv) {
                sf.SetInt(d.name, d.type, nv);
                res.changes++;
                did = true;
            }
            if (std::strcmp(d.key, "hearts") == 0) {
                int32_t life = 0;
                if (sf.GetInt("PlayerStatus.Life", T_INT, &life) && life != nv) {
                    sf.SetInt("PlayerStatus.Life", T_INT, nv);
                    res.changes++;
                    did = true;
                }
            }
        }
        note_changed(did);
    }

    size_t nslots = 0;
    const SlotDef *slots = SlotDefs(&nslots);
    for (size_t i = 0; i < nslots; i++) {
        const SlotDef &d = slots[i];
        auto it = values.find(d.key);
        if (it == values.end()) continue;
        std::string key = std::string("Pouch.") + d.pouch + ".ValidNum";
        size_t start = 0;
        uint32_t n = 0;
        if (!sf.IntArray(key.c_str(), &start, &n) || n == 0) continue;
        int32_t cur = 0;
        for (uint32_t k = 0; k < n; k++) cur = std::max(cur, sf.I32(start + (size_t)k * 4));
        int32_t v = (int32_t)std::llround(ClampD(it->second, cur, d.max_value));
        if (v < cur) v = cur;
        bool did = false;
        for (uint32_t k = 0; k < n; k++) {
            if (sf.I32(start + (size_t)k * 4) != v) {
                sf.WInt(start + (size_t)k * 4, v);
                res.changes++;
                did = true;
            }
        }
        note_changed(did);
    }

    size_t nitems = 0;
    const ItemDef *items = ItemDefs(&nitems);
    for (size_t i = 0; i < nitems; i++) {
        auto it = values.find(items[i].key);
        if (it == values.end()) continue;
        std::string pouch;
        uint32_t idx = 0;
        if (!FindItem(sf, items[i].item, &pouch, &idx)) continue;
        size_t start = 0;
        uint32_t n = 0;
        if (!FindItemStock(sf, pouch, &start, &n) || idx >= n) continue;
        int32_t v = (int32_t)std::llround(ClampD(it->second, 1, 999));
        int32_t old = sf.I32(start + (size_t)idx * 4);
        if (old != v) {
            sf.WInt(start + (size_t)idx * 4, v);
            res.changes++;
            note_changed(true);
        }
    }

    if (repair) {
        std::vector<std::pair<std::string, std::pair<uint32_t, int>>> worn;
        sf.WornGear(&worn);
        for (const auto &w : worn) {
            const std::string &pouch = w.first;
            uint32_t idx = w.second.first;
            int top = w.second.second;
            std::string life_key = "Pouch." + pouch + ".Content.Life";
            size_t start = 0;
            uint32_t n = 0;
            if (!sf.IntArray(life_key.c_str(), &start, &n) || idx >= n) continue;
            sf.WInt(start + (size_t)idx * 4, top);
            res.changes++;
            res.repaired++;
        }
        if (res.repaired > 0) res.fields++;
    }

    return true;
}

// values: form values keyed by FieldInfo::key. Missing keys are left untouched; unknown keys are ignored.
// Writing is skipped when nothing changes. Performs the full modify + atomic replace.
inline ApplyResult ApplyPath(const std::string &path, const std::map<std::string, double> &values, bool repair) {
    ApplyResult res;
    std::vector<uint8_t> bytes;
    if (!ReadWholeFile(path, &bytes, &res.error)) return res;
    SaveFile sf;
    sf.data = bytes;
    if (!sf.Parse(&res.error)) return res;
    if (!ApplyEdits(sf, values, repair, res)) return res;
    if (res.changes > 0) {
        if (!WriteAtomic(path, sf.data, &res.error)) return res;
    }
    res.ok = true;
    return res;
}

}  // namespace totk_save