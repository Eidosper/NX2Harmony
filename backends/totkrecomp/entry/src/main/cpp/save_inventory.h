// Extended TotK progress.sav operations: full stack pouches, weapon/bow/shield bonuses, fuses, armor and towers.
//
// Rules follow the MIT-licensed chamoy223/totk-save-editor-mod-menu (Inventory.cs, SaveFile.cs): item names and
// upgrade variants in the catalog, per-slot parallel arrays, effect types as MurmurHash3("AttackUp") etc., weapon
// fuse parts under hash 0x80707cad with ExtraLife/RecordExtraLife, shield fuse parts under 0xc95833d9, Skyview Tower
// booleans under IsActivateCannon/IsOpenCannon/IsVisitLocation.TowerNN. All writes stay inside existing arrays; the
// file is rewritten atomically only after every operation in the batch succeeds.
#pragma once

#include "save_editor_core.h"

#include <cstdarg>
#include <set>

namespace totk_save {

constexpr uint32_t kSpecialPartsCountHash = 0x60d16ab0u;
constexpr uint32_t kWeaponUnknownIntHash = 0x6796852bu;
constexpr uint32_t kWeaponFuseHash = 0x80707cadu;
constexpr uint32_t kShieldUnknownIntHash = 0x7a20968bu;
constexpr uint32_t kShieldFuseHash = 0xc95833d9u;
constexpr uint32_t kMaterialUnknownIntA = 0xb532a540u;
constexpr uint32_t kMaterialUnknownIntB = 0xe50dcb79u;
constexpr uint32_t kSpecialPartsUnknownInt = 0x3bdba89cu;
constexpr uint32_t kArmorEquipHashes[] = {0x632017b5u, 0x94ce9bbfu, 0xc88d0a1eu, 0x35ebdbb6u};

struct EffectDef {
    const char *name;
    uint32_t hash;
    int def_value;
};

inline const EffectDef *EffectDefs(size_t *n) {
    static const EffectDef defs[] = {
        {"None", Hash("None"), 0},
        {"AttackUp", Hash("AttackUp"), 5},
        {"AttackUpPlus", Hash("AttackUpPlus"), 10},
        {"DurabilityUp", Hash("DurabilityUp"), 5},
        {"DurabilityUpPlus", Hash("DurabilityUpPlus"), 10},
        {"FinishBlow", Hash("FinishBlow"), 1},
        {"LongThrow", Hash("LongThrow"), 1},
        {"RapidFire", Hash("RapidFire"), 1},
        {"ThreeWayZoom", Hash("ThreeWayZoom"), 1},
        {"FiveWay", Hash("FiveWay"), 5},
        {"GuardUp", Hash("GuardUp"), 5},
        {"GuardUpPlus", Hash("GuardUpPlus"), 10},
    };
    if (n) *n = sizeof(defs) / sizeof(defs[0]);
    return defs;
}

inline const EffectDef *FindEffectByName(const std::string &name) {
    size_t n = 0;
    const EffectDef *d = EffectDefs(&n);
    for (size_t i = 0; i < n; i++)
        if (name == d[i].name) return &d[i];
    return nullptr;
}

inline const EffectDef *FindEffectByHash(uint32_t hash) {
    size_t n = 0;
    const EffectDef *d = EffectDefs(&n);
    for (size_t i = 0; i < n; i++)
        if (hash == d[i].hash) return &d[i];
    return nullptr;
}

inline std::string EffectNameFromHash(uint32_t hash) {
    const EffectDef *d = FindEffectByHash(hash);
    if (d) return d->name;
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08x", hash);
    return buf;
}

inline bool EffectAllowedForPouch(const std::string &pouch, const std::string &name) {
    if (name == "None") return true;
    if (pouch == "Weapon") {
        return name == "AttackUp" || name == "AttackUpPlus" || name == "DurabilityUp" ||
               name == "DurabilityUpPlus" || name == "FinishBlow" || name == "LongThrow";
    }
    if (pouch == "Bow") {
        return name == "AttackUp" || name == "AttackUpPlus" || name == "DurabilityUp" ||
               name == "DurabilityUpPlus" || name == "RapidFire" || name == "FiveWay";
    }
    if (pouch == "Shield") {
        return name == "GuardUp" || name == "GuardUpPlus" || name == "DurabilityUp" ||
               name == "DurabilityUpPlus";
    }
    return false;
}

inline int EffectDefaultValue(const std::string &pouch, const std::string &name) {
    (void)pouch;
    const EffectDef *d = FindEffectByName(name);
    return d ? d->def_value : 1;
}

inline bool GearLocked(const std::string &id) {
    return id == "Weapon_Sword_070" || id == "Weapon_Sword_070_Broken";
}

inline bool IsStackPouch(const std::string &p) {
    return p == "Material" || p == "SpecialParts" || p == "KeyItem" || p == "Arrow" || p == "Food";
}
inline bool IsGearPouch(const std::string &p) { return p == "Weapon" || p == "Bow" || p == "Shield"; }
inline bool StackRemovable(const std::string &p) { return p == "Material" || p == "SpecialParts"; }
// Food only accepts static actor-id dishes from the bundled catalog (boiled/roasted/chilled);
// dynamic multi-ingredient meals are intentionally not generated.
inline bool StackAddable(const std::string &p) { return p == "Material" || p == "SpecialParts" || p == "KeyItem" || p == "Food"; }

inline bool ValidId(const std::string &s) {
    if (s.empty() || s.size() > 63) return false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7f || c == '|') return false;
    return true;
}

inline bool ValidArmorId(const std::string &s) {
    if (s.size() < 7 || s.compare(0, 6, "Armor_") != 0) return false;
    for (unsigned char c : s) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

inline std::string GearKey(const std::string &pouch, const char *field) {
    return "Pouch." + pouch + ".Content." + field;
}

inline bool StackCountArray(const SaveFile &sf, const std::string &pouch, size_t *start, uint32_t *count) {
    if (pouch == "SpecialParts") return sf.IntArrayHash(kSpecialPartsCountHash, start, count);
    return sf.IntArray(GearKey(pouch, "StockNum").c_str(), start, count);
}

struct GearSpec {
    const char *pouch;
    bool has_extra;
    bool has_record;
    bool has_unknown_int;
    uint32_t unknown_int_hash;
    int unknown_int_default;
    bool has_fuse;
    uint32_t fuse_hash;
};

inline const GearSpec *GearSpecFor(const std::string &p) {
    static const GearSpec specs[] = {
        {"Weapon", true, true, true, kWeaponUnknownIntHash, 0, true, kWeaponFuseHash},
        {"Bow", false, false, false, 0, 0, false, 0},
        {"Shield", true, false, true, kShieldUnknownIntHash, -1, true, kShieldFuseHash},
    };
    for (const GearSpec &s : specs)
        if (p == s.pouch) return &s;
    return nullptr;
}

inline void GearColumnHashes(const std::string &p, std::vector<uint32_t> *out) {
    out->clear();
    auto add = [&](const char *field) { out->push_back(Hash(GearKey(p, field))); };
    add("Name");
    add("Life");
    if (p == "Weapon") {
        add("ExtraLife");
        add("RecordExtraLife");
        out->push_back(kWeaponUnknownIntHash);
        out->push_back(kWeaponFuseHash);
        add("Effect.Type");
        add("Effect.Value");
    } else if (p == "Bow") {
        add("Effect.Type");
        add("Effect.Value");
    } else if (p == "Shield") {
        add("ExtraLife");
        add("Effect.Type");
        add("Effect.Value");
        out->push_back(kShieldUnknownIntHash);
        out->push_back(kShieldFuseHash);
    }
}

// Entry type-aware array lookup for unnamed and named save keys.
inline bool ArrayEntryByHash(const SaveFile &sf, uint32_t hash, bool *is_string, size_t *start, uint32_t *count) {
    const Entry *e = sf.FindHash(hash);
    if (!e) return false;
    if (e->type == T_S64_ARR) {
        *is_string = true;
        return sf.StringArrayHash(hash, start, count);
    }
    if (e->type == T_INT_ARR || e->type == T_ENUM_ARR) {
        *is_string = false;
        return sf.IntArrayHash(hash, start, count);
    }
    return false;
}

inline int GearCapacity(const SaveFile &sf, const std::string &pouch) {
    size_t ns = 0, vs = 0;
    uint32_t nn = 0, vn = 0;
    if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn)) return 0;
    if (sf.IntArray(("Pouch." + pouch + ".ValidNum").c_str(), &vs, &vn) && vn > 0) {
        int v = sf.I32(vs);
        if (v >= 0 && (uint32_t)v < nn) return v;
    }
    return (int)nn;
}

inline int LastUsedIn(const SaveFile &sf, size_t start, uint32_t count) {
    int last = -1;
    for (uint32_t i = 0; i < count; i++)
        if (!sf.StringAt(start, i).empty()) last = (int)i;
    return last;
}

inline void ArmorWornSlots(const SaveFile &sf, std::set<int> *out) {
    for (uint32_t h : kArmorEquipHashes) {
        size_t st = 0;
        uint32_t n = 0;
        if (!sf.IntArrayHash(h, &st, &n)) continue;
        for (uint32_t i = 0; i < n; i++) {
            int32_t v = sf.I32(st + (size_t)i * 4);
            if (v >= 0) out->insert((int)v);
        }
    }
}

struct StackSlotInfo {
    std::string pouch;
    int slot = 0;
    std::string id;
    int count = 0;
    bool editable = true;
    bool removable = true;
};

struct GearSlotInfo {
    std::string pouch;
    int slot = 0;
    std::string id;
    int life = 0;
    int max_life = 0;
    uint32_t effect_hash = 0;
    std::string effect;
    int effect_value = 0;
    std::string fuse;
    int extra_life = 0;
    int record_extra_life = -1;
    bool locked = false;
    bool removable = true;
};

struct ArmorSlotInfo {
    int slot = 0;
    std::string id;
    bool worn = false;
    bool removable = true;
};

struct TowerInfo {
    int n = 1;
    bool on = false;
    bool locked = false;
};

struct InventoryInfo {
    bool ok = false;
    std::string error;
    uint64_t size = 0;
    int cap_weapon = 0;
    int cap_bow = 0;
    int cap_shield = 0;
    std::vector<StackSlotInfo> stacks;
    std::vector<GearSlotInfo> gears;
    std::vector<ArmorSlotInfo> armors;
    bool has_towers = false;
    std::vector<TowerInfo> towers;
};

inline void TowerKeysFor(int n, std::string *activate, std::string *open, std::string *visit) {
    char suffix[16];
    std::snprintf(suffix, sizeof suffix, "Tower%02d", n);
    *activate = std::string("IsActivateCannon.") + suffix;
    *open = std::string("IsOpenCannon.") + suffix;
    *visit = std::string("IsVisitLocation.") + suffix;
}

inline bool ReadBoolKey(const SaveFile &sf, const std::string &key, bool *out) {
    int32_t v = 0;
    if (!sf.GetInt(key.c_str(), T_BOOL, &v)) return false;
    *out = v != 0;
    return true;
}

inline InventoryInfo InspectInventoryBytes(const std::vector<uint8_t> &bytes) {
    InventoryInfo r;
    SaveFile sf;
    sf.data = bytes;
    if (!sf.Parse(&r.error)) return r;
    r.cap_weapon = GearCapacity(sf, "Weapon");
    r.cap_bow = GearCapacity(sf, "Bow");
    r.cap_shield = GearCapacity(sf, "Shield");

    const char *stackPouches[] = {"Material", "SpecialParts", "KeyItem", "Arrow", "Food"};
    for (const char *pp : stackPouches) {
        std::string pouch(pp);
        size_t ns = 0, cs = 0;
        uint32_t nn = 0, cn = 0;
        if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn)) continue;
        bool hasCount = StackCountArray(sf, pouch, &cs, &cn);
        for (uint32_t i = 0; i < nn; i++) {
            std::string id = sf.StringAt(ns, i);
            if (id.empty()) continue;
            StackSlotInfo s;
            s.pouch = pouch;
            s.slot = (int)i;
            s.id = id;
            if (hasCount && i < cn) {
                s.count = sf.I32(cs + (size_t)i * 4);
                s.editable = s.count >= 0;
            } else {
                s.count = -1;
                s.editable = false;
            }
            s.removable = StackRemovable(pouch);
            r.stacks.push_back(s);
        }
    }

    const char *gearPouches[] = {"Weapon", "Bow", "Shield"};
    for (const char *pp : gearPouches) {
        std::string pouch(pp);
        size_t ns = 0, ls = 0, ks = 0, vs = 0, es = 0, rs = 0, fs = 0;
        uint32_t nn = 0, ln = 0, kn = 0, vn = 0, en = 0, rn = 0, fn = 0;
        if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn)) continue;
        if (!sf.IntArray(GearKey(pouch, "Life").c_str(), &ls, &ln)) continue;
        bool hasKind = sf.IntArray(GearKey(pouch, "Effect.Type").c_str(), &ks, &kn);
        bool hasVal = sf.IntArray(GearKey(pouch, "Effect.Value").c_str(), &vs, &vn);
        bool hasExtra = sf.IntArray(GearKey(pouch, "ExtraLife").c_str(), &es, &en);
        bool hasRec = pouch == "Weapon" && sf.IntArray(GearKey(pouch, "RecordExtraLife").c_str(), &rs, &rn);
        const GearSpec *spec = GearSpecFor(pouch);
        bool hasFuse = spec && spec->has_fuse && sf.StringArrayHash(spec->fuse_hash, &fs, &fn);
        for (uint32_t i = 0; i < nn; i++) {
            std::string id = sf.StringAt(ns, i);
            if (id.empty()) continue;
            GearSlotInfo g;
            g.pouch = pouch;
            g.slot = (int)i;
            g.id = id;
            g.life = i < ln ? sf.I32(ls + (size_t)i * 4) : 0;
            g.max_life = MaxDurability(id);
            g.effect_hash = (hasKind && i < kn) ? sf.U32(ks + (size_t)i * 4) : 0;
            g.effect = EffectNameFromHash(g.effect_hash);
            g.effect_value = (hasVal && i < vn) ? sf.I32(vs + (size_t)i * 4) : 0;
            g.fuse = (hasFuse && i < fn) ? sf.StringAt(fs, i) : "";
            g.extra_life = (hasExtra && i < en) ? sf.I32(es + (size_t)i * 4) : 0;
            g.record_extra_life = (hasRec && i < rn) ? sf.I32(rs + (size_t)i * 4) : -1;
            g.locked = GearLocked(id);
            g.removable = !g.locked;
            r.gears.push_back(g);
        }
    }

    {
        size_t ns = 0;
        uint32_t nn = 0;
        if (sf.StringArray(GearKey("Armor", "Name").c_str(), &ns, &nn)) {
            int last = LastUsedIn(sf, ns, nn);
            std::set<int> worn;
            ArmorWornSlots(sf, &worn);
            for (uint32_t i = 0; i < nn; i++) {
                std::string id = sf.StringAt(ns, i);
                if (id.empty()) continue;
                ArmorSlotInfo a;
                a.slot = (int)i;
                a.id = id;
                a.worn = worn.count((int)i) != 0;
                a.removable = !a.worn && !((int)i != last && worn.count(last) != 0);
                r.armors.push_back(a);
            }
        }
    }

    {
        std::string a0, o0, v0;
        TowerKeysFor(1, &a0, &o0, &v0);
        if (sf.Has(a0.c_str())) {
            r.has_towers = true;
            for (int n = 1; n <= 15; n++) {
                std::string ka, ko, kv;
                TowerKeysFor(n, &ka, &ko, &kv);
                bool on = false;
                ReadBoolKey(sf, ka, &on);
                TowerInfo t;
                t.n = n;
                t.on = on;
                t.locked = (n == 1 && on);
                r.towers.push_back(t);
            }
        }
    }

    r.size = sf.data.size();
    r.ok = true;
    return r;
}

inline InventoryInfo InspectInventoryPath(const std::string &path) {
    InventoryInfo r;
    std::vector<uint8_t> bytes;
    if (!ReadWholeFile(path, &bytes, &r.error)) return r;
    return InspectInventoryBytes(bytes);
}

inline std::string TrimOp(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}

inline void SplitOp(const std::string &line, std::vector<std::string> *out) {
    out->clear();
    size_t start = 0;
    while (true) {
        size_t pos = line.find('|', start);
        if (pos == std::string::npos) {
            out->push_back(line.substr(start));
            break;
        }
        out->push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
}

inline bool ParseIntStrict(const std::string &s, int *out) {
    if (s.empty()) return false;
    char *end = nullptr;
    errno = 0;
    long v = std::strtol(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0') return false;
    *out = (int)v;
    return true;
}

inline bool ParseBoolStrict(const std::string &s, bool *out) {
    if (s == "1" || s == "true" || s == "on") {
        *out = true;
        return true;
    }
    if (s == "0" || s == "false" || s == "off") {
        *out = false;
        return true;
    }
    return false;
}

// Applies newline-separated ops to sf:
//   setStack|pouch|slot|count          addStack|pouch|id|count
//   fillStacks|pouch|value             remove|pouch|slot
//   setGearLife|pouch|slot|life        setEffect|pouch|slot|name|value
//   setFuse|pouch|slot|part|fuseLife|recordLife
//   addGear|pouch|id|maxLife           duplicate|pouch|slot
//   addArmor|id                        setArmor|slot|id
//   tower|n|on
// Validation is transactional: nothing is written to disk unless every op succeeds (WriteAtomic happens in
// ApplyWithOpsPath).
inline bool ApplyOpsToSave(SaveFile &sf, const std::string &ops, ApplyResult &res) {
    auto fail = [&](const std::string &msg) {
        res.ok = false;
        res.error = msg;
        return false;
    };
    auto parse_i = [&](const std::vector<std::string> &f, size_t i, int *out) -> bool {
        if (i >= f.size() || !ParseIntStrict(f[i], out)) return false;
        return true;
    };

    auto write_int_arr = [&](uint32_t hash, uint32_t idx, int32_t v, bool *did, std::string *err) -> bool {
        size_t st = 0;
        uint32_t n = 0;
        if (!sf.IntArrayHash(hash, &st, &n) || idx >= n) {
            *err = "存档缺少对应的数组字段";
            return false;
        }
        if (sf.I32(st + (size_t)idx * 4) != v) {
            sf.WriteIntAt(st, idx, v);
            res.changes++;
            *did = true;
        }
        return true;
    };
    auto write_str_arr = [&](uint32_t hash, uint32_t idx, const std::string &v, bool *did, std::string *err) -> bool {
        size_t st = 0;
        uint32_t n = 0;
        if (!sf.StringArrayHash(hash, &st, &n) || idx >= n) {
            *err = "存档缺少对应的字符串数组字段";
            return false;
        }
        if (sf.StringAt(st, idx) != v) {
            sf.WriteStringAt(st, idx, v);
            res.changes++;
            *did = true;
        }
        return true;
    };
    auto read_gear_slot = [&](const std::string &pouch, int slot, std::string *id, std::string *err) -> bool {
        size_t ns = 0;
        uint32_t nn = 0;
        if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn)) {
            *err = "存档缺少该背包字段";
            return false;
        }
        if (slot < 0 || (uint32_t)slot >= nn) {
            *err = "槽位索引超出范围";
            return false;
        }
        *id = sf.StringAt(ns, (uint32_t)slot);
        if (id->empty()) {
            *err = "该槽位没有装备";
            return false;
        }
        return true;
    };
    auto validate_gear_write = [&](const std::string &pouch, uint32_t j, std::string *err) -> bool {
        std::vector<uint32_t> cols;
        GearColumnHashes(pouch, &cols);
        for (uint32_t h : cols) {
            bool is_str = false;
            size_t st = 0;
            uint32_t n = 0;
            if (!ArrayEntryByHash(sf, h, &is_str, &st, &n)) {
                *err = "存档缺少装备数组字段，无法添加";
                return false;
            }
            if (j >= n) {
                *err = "装备数组长度不足，无法添加";
                return false;
            }
        }
        return true;
    };
    auto shift_equip_index = [&](const std::string &pouch, int slot, bool *did) {
        size_t es = 0;
        uint32_t en = 0;
        if (!sf.IntArray(("Pouch." + pouch + ".EquipIndex").c_str(), &es, &en)) return;
        for (uint32_t j = 0; j < en; j++) {
            int32_t v = sf.I32(es + (size_t)j * 4);
            int32_t nv = v;
            if (v == slot) nv = -1;
            else if (v > slot) nv = v - 1;
            if (nv != v) {
                sf.WriteIntAt(es, j, nv);
                res.changes++;
                *did = true;
            }
        }
    };
    auto shift_columns = [&](const std::string &pouch, const std::vector<uint32_t> &cols, int slot, int last,
                             bool *did, std::string *err) -> bool {
        for (uint32_t h : cols) {
            bool is_str = false;
            size_t st = 0;
            uint32_t n = 0;
            if (!ArrayEntryByHash(sf, h, &is_str, &st, &n)) continue;  // reference skips missing columns
            if ((uint32_t)last >= n) {
                *err = "该背包数组长度不一致";
                return false;
            }
            if (is_str) {
                for (int j = slot; j < last; j++) {
                    std::string a = sf.StringAt(st, (uint32_t)j);
                    std::string b = sf.StringAt(st, (uint32_t)(j + 1));
                    if (a != b) {
                        sf.WriteStringAt(st, (uint32_t)j, b);
                        res.changes++;
                        *did = true;
                    }
                }
                if (!sf.StringAt(st, (uint32_t)last).empty()) {
                    sf.WriteStringAt(st, (uint32_t)last, "");
                    res.changes++;
                    *did = true;
                }
            } else {
                const Entry *e = sf.FindHash(h);
                int32_t def = (e && e->type == T_ENUM_ARR) ? (int32_t)Hash("None") : -1;
                for (int j = slot; j < last; j++) {
                    int32_t a = sf.I32(st + (size_t)j * 4);
                    int32_t b = sf.I32(st + (size_t)(j + 1) * 4);
                    if (a != b) {
                        sf.WriteIntAt(st, (uint32_t)j, b);
                        res.changes++;
                        *did = true;
                    }
                }
                if (sf.I32(st + (size_t)last * 4) != def) {
                    sf.WriteIntAt(st, (uint32_t)last, def);
                    res.changes++;
                    *did = true;
                }
            }
        }
        return true;
    };

    size_t pos = 0;
    int line_no = 0;
    while (pos <= ops.size()) {
        size_t nl = ops.find('\n', pos);
        std::string line = TrimOp(nl == std::string::npos ? ops.substr(pos) : ops.substr(pos, nl - pos));
        line_no++;
        if (nl == std::string::npos) {
            if (line.empty()) break;
        } else if (line.empty()) {
            pos = nl + 1;
            continue;
        }
        if (line[0] == '#') {
            pos = nl + 1;
            if (nl == std::string::npos) break;
            continue;
        }
        std::vector<std::string> f;
        SplitOp(line, &f);
        const std::string &op = f[0];
        bool did = false;
        std::string err;

        if (op == "setStack") {
            if (f.size() != 4) return fail("setStack 参数错误");
            std::string pouch = f[1];
            int slot = 0, count = 0;
            if (!IsStackPouch(pouch) || !parse_i(f, 2, &slot) || !parse_i(f, 3, &count))
                return fail("setStack 参数错误");
            size_t ns = 0, cs = 0;
            uint32_t nn = 0, cn = 0;
            if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn) ||
                !StackCountArray(sf, pouch, &cs, &cn))
                return fail("存档缺少该物品袋字段");
            if (slot < 0 || (uint32_t)slot >= nn || (uint32_t)slot >= cn ||
                sf.StringAt(ns, (uint32_t)slot).empty())
                return fail("该物品槽为空或索引无效");
            int32_t old = sf.I32(cs + (size_t)slot * 4);
            if (old < 0) return fail("该物品数量不可修改");
            int32_t nv = (int32_t)std::max(1, std::min(999, count));
            if (old != nv) {
                sf.WriteIntAt(cs, (uint32_t)slot, nv);
                res.changes++;
                did = true;
            }
        } else if (op == "addStack") {
            if (f.size() != 4) return fail("addStack 参数错误");
            std::string pouch = f[1], id = f[2];
            int count = 0;
            if (!StackAddable(pouch) || !ValidId(id) || !parse_i(f, 3, &count))
                return fail("addStack 参数错误");
            size_t ns = 0, cs = 0;
            uint32_t nn = 0, cn = 0;
            if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn) ||
                !StackCountArray(sf, pouch, &cs, &cn))
                return fail("存档缺少该物品袋字段");
            for (uint32_t i = 0; i < nn; i++)
                if (sf.StringAt(ns, i) == id) return fail("背包中已拥有该物品，请修改数量而不是重复添加");
            int last = LastUsedIn(sf, ns, nn);
            uint32_t j = (uint32_t)(last + 1);
            if (j >= nn || j >= cn) return fail("该物品袋已满");
            sf.WriteStringAt(ns, j, id);
            sf.WriteIntAt(cs, j, (int32_t)std::max(1, std::min(999, count)));
            res.changes += 2;
            did = true;
        } else if (op == "fillStacks") {
            if (f.size() != 3) return fail("fillStacks 参数错误");
            std::string pouch = f[1];
            int value = 0;
            if (!IsStackPouch(pouch) || !parse_i(f, 2, &value)) return fail("fillStacks 参数错误");
            int32_t nv = (int32_t)std::max(1, std::min(999, value));
            size_t ns = 0, cs = 0;
            uint32_t nn = 0, cn = 0;
            if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn) ||
                !StackCountArray(sf, pouch, &cs, &cn))
                return fail("存档缺少该物品袋字段");
            for (uint32_t i = 0; i < nn && i < cn; i++) {
                if (sf.StringAt(ns, i).empty()) continue;
                int32_t old = sf.I32(cs + (size_t)i * 4);
                if (old >= 0 && old != nv) {
                    sf.WriteIntAt(cs, i, nv);
                    res.changes++;
                    did = true;
                }
            }
        } else if (op == "remove") {
            if (f.size() != 3) return fail("remove 参数错误");
            std::string pouch = f[1];
            int slot = 0;
            if (!parse_i(f, 2, &slot) || slot < 0) return fail("remove 参数错误");
            if (pouch == "Armor") {
                size_t ns = 0;
                uint32_t nn = 0;
                if (!sf.StringArray(GearKey("Armor", "Name").c_str(), &ns, &nn))
                    return fail("存档缺少防具字段");
                int last = LastUsedIn(sf, ns, nn);
                if ((uint32_t)slot >= nn || slot > last || sf.StringAt(ns, (uint32_t)slot).empty())
                    return fail("防具槽为空或索引无效");
                std::set<int> worn;
                ArmorWornSlots(sf, &worn);
                if (worn.count(slot)) return fail("这件防具正穿在身上，请先在游戏里脱下并保存后再删");
                if (last != slot && worn.count(last))
                    return fail("最后一件防具正穿在身上，无法用它填补空位");
                if (last != slot) {
                    std::string lastId = sf.StringAt(ns, (uint32_t)last);
                    sf.WriteStringAt(ns, (uint32_t)slot, lastId);
                    sf.WriteStringAt(ns, (uint32_t)last, "");
                    res.changes += 2;
                } else {
                    sf.WriteStringAt(ns, (uint32_t)last, "");
                    res.changes++;
                }
                did = true;
            } else if (IsGearPouch(pouch)) {
                std::string id;
                if (!read_gear_slot(pouch, slot, &id, &err)) return fail(err);
                if (GearLocked(id)) return fail("剧情装备不可删除");
                size_t ns = 0;
                uint32_t nn = 0;
                sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn);
                int last = LastUsedIn(sf, ns, nn);
                if (slot > last) return fail("装备槽索引无效");
                std::vector<uint32_t> cols;
                GearColumnHashes(pouch, &cols);
                if (!shift_columns(pouch, cols, slot, last, &did, &err)) return fail(err);
                shift_equip_index(pouch, slot, &did);
            } else if (StackRemovable(pouch)) {
                size_t ns = 0;
                uint32_t nn = 0;
                if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn))
                    return fail("存档缺少该物品袋字段");
                int last = LastUsedIn(sf, ns, nn);
                if ((uint32_t)slot >= nn || slot > last || sf.StringAt(ns, (uint32_t)slot).empty())
                    return fail("物品槽为空或索引无效");
                std::vector<uint32_t> cols;
                cols.push_back(Hash(GearKey(pouch, "Name")));
                cols.push_back(Hash(GearKey(pouch, "StockNum")));
                if (pouch == "Material") {
                    cols.push_back(kMaterialUnknownIntA);
                    cols.push_back(kMaterialUnknownIntB);
                } else {
                    cols[1] = kSpecialPartsCountHash;
                    cols.push_back(kSpecialPartsUnknownInt);
                }
                if (!shift_columns(pouch, cols, slot, last, &did, &err)) return fail(err);
                shift_equip_index(pouch, slot, &did);
            } else {
                return fail("该物品袋不支持删除");
            }
        } else if (op == "setGearLife") {
            if (f.size() != 4) return fail("setGearLife 参数错误");
            std::string pouch = f[1], id;
            int slot = 0, life = 0;
            if (!IsGearPouch(pouch) || !parse_i(f, 2, &slot) || !parse_i(f, 3, &life))
                return fail("setGearLife 参数错误");
            if (!read_gear_slot(pouch, slot, &id, &err)) return fail(err);
            int32_t nv = (int32_t)std::max(0, std::min(999, life));
            if (!write_int_arr(Hash(GearKey(pouch, "Life")), (uint32_t)slot, nv, &did, &err))
                return fail(err);
        } else if (op == "setEffect") {
            if (f.size() != 5) return fail("setEffect 参数错误");
            std::string pouch = f[1], id, name = f[3];
            int slot = 0, value = 0;
            if (!IsGearPouch(pouch) || !parse_i(f, 2, &slot) || !parse_i(f, 4, &value))
                return fail("setEffect 参数错误");
            if (!read_gear_slot(pouch, slot, &id, &err)) return fail(err);
            if (GearLocked(id)) return fail("剧情装备不能修改词条");
            const EffectDef *eff = FindEffectByName(name);
            if (!eff) return fail("未知词条");
            if (!EffectAllowedForPouch(pouch, name)) return fail("该装备类型不支持这个词条");
            int32_t nv = name == "None" ? 0 : (int32_t)std::max(0, std::min(120, value));
            if (!write_int_arr(Hash(GearKey(pouch, "Effect.Type")), (uint32_t)slot, (int32_t)eff->hash, &did,
                               &err))
                return fail(err);
            if (!write_int_arr(Hash(GearKey(pouch, "Effect.Value")), (uint32_t)slot, nv, &did, &err))
                return fail(err);
        } else if (op == "setFuse") {
            if (f.size() != 6) return fail("setFuse 参数错误");
            std::string pouch = f[1], id, part = f[3];
            int slot = 0, fuseLife = 0, recLife = 0;
            if (!IsGearPouch(pouch) || !parse_i(f, 2, &slot) || !parse_i(f, 4, &fuseLife) ||
                !parse_i(f, 5, &recLife))
                return fail("setFuse 参数错误");
            if (pouch == "Bow") return fail("弓不能融合余料");
            if (!part.empty() && !ValidId(part)) return fail("融合部件 ID 无效");
            if (!read_gear_slot(pouch, slot, &id, &err)) return fail(err);
            if (GearLocked(id)) return fail("剧情装备不能修改融合");
            const GearSpec *spec = GearSpecFor(pouch);
            if (!spec || !spec->has_fuse) return fail("该装备类型不支持融合");
            size_t fs = 0;
            uint32_t fn = 0;
            if (!sf.StringArrayHash(spec->fuse_hash, &fs, &fn) || (uint32_t)slot >= fn)
                return fail("存档缺少融合字段");
            if (sf.StringAt(fs, (uint32_t)slot) != part) {
                sf.WriteStringAt(fs, (uint32_t)slot, part);
                res.changes++;
                did = true;
            }
            if (pouch == "Weapon") {
                int32_t extra = 0, rec = -1;
                if (part.empty()) {
                    extra = 0;
                    rec = -1;
                } else {
                    extra = (int32_t)std::max(0, std::min(999, fuseLife));
                    rec = (int32_t)std::max(-1, std::min(999, recLife));
                    if (rec < 0 || rec < extra) rec = extra;
                }
                if (!write_int_arr(Hash(GearKey(pouch, "ExtraLife")), (uint32_t)slot, extra, &did, &err))
                    return fail(err);
                if (!write_int_arr(Hash(GearKey(pouch, "RecordExtraLife")), (uint32_t)slot, rec, &did, &err))
                    return fail(err);
            }
        } else if (op == "addGear") {
            if (f.size() != 4) return fail("addGear 参数错误");
            std::string pouch = f[1], id = f[2];
            int maxLife = 0;
            if (!IsGearPouch(pouch) || !ValidId(id) || !parse_i(f, 3, &maxLife))
                return fail("addGear 参数错误");
            size_t ns = 0;
            uint32_t nn = 0;
            if (!sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn))
                return fail("存档缺少该装备袋字段");
            int last = LastUsedIn(sf, ns, nn);
            int cap = GearCapacity(sf, pouch);
            uint32_t j = (uint32_t)(last + 1);
            if ((int)j >= cap) return fail("已解锁的装备栏已满");
            if (!validate_gear_write(pouch, j, &err)) return fail(err);
            int32_t full = (int32_t)std::max(1, std::min(999, maxLife));
            write_str_arr(Hash(GearKey(pouch, "Name")), j, id, &did, &err);
            write_int_arr(Hash(GearKey(pouch, "Life")), j, full, &did, &err);
            write_int_arr(Hash(GearKey(pouch, "Effect.Type")), j, (int32_t)Hash("None"), &did, &err);
            write_int_arr(Hash(GearKey(pouch, "Effect.Value")), j, 0, &did, &err);
            if (pouch == "Weapon") {
                write_int_arr(Hash(GearKey(pouch, "ExtraLife")), j, 0, &did, &err);
                write_int_arr(Hash(GearKey(pouch, "RecordExtraLife")), j, -1, &did, &err);
                write_int_arr(kWeaponUnknownIntHash, j, 0, &did, &err);
                write_str_arr(kWeaponFuseHash, j, "", &did, &err);
            } else if (pouch == "Shield") {
                write_int_arr(Hash(GearKey(pouch, "ExtraLife")), j, 0, &did, &err);
                write_int_arr(kShieldUnknownIntHash, j, -1, &did, &err);
                write_str_arr(kShieldFuseHash, j, "", &did, &err);
            }
            did = true;
        } else if (op == "duplicate") {
            if (f.size() != 3) return fail("duplicate 参数错误");
            std::string pouch = f[1], id;
            int slot = 0;
            if (!IsGearPouch(pouch) || !parse_i(f, 2, &slot)) return fail("duplicate 参数错误");
            if (!read_gear_slot(pouch, slot, &id, &err)) return fail(err);
            if (GearLocked(id)) return fail("剧情装备不可复制");
            size_t ns = 0;
            uint32_t nn = 0;
            sf.StringArray(GearKey(pouch, "Name").c_str(), &ns, &nn);
            int last = LastUsedIn(sf, ns, nn);
            int cap = GearCapacity(sf, pouch);
            uint32_t j = (uint32_t)(last + 1);
            if ((int)j >= cap) return fail("已解锁的装备栏已满");
            if (!validate_gear_write(pouch, j, &err)) return fail(err);
            std::vector<uint32_t> cols;
            GearColumnHashes(pouch, &cols);
            for (uint32_t h : cols) {
                bool is_str = false;
                size_t st = 0;
                uint32_t n = 0;
                if (!ArrayEntryByHash(sf, h, &is_str, &st, &n) || (uint32_t)slot >= n || j >= n)
                    return fail("存档缺少装备数组字段，无法复制");
            }
            for (uint32_t h : cols) {
                bool is_str = false;
                size_t st = 0;
                uint32_t n = 0;
                ArrayEntryByHash(sf, h, &is_str, &st, &n);
                if (is_str) {
                    std::string v = sf.StringAt(st, (uint32_t)slot);
                    if (sf.StringAt(st, j) != v) {
                        sf.WriteStringAt(st, j, v);
                        res.changes++;
                    }
                } else {
                    int32_t v = sf.I32(st + (size_t)slot * 4);
                    if (sf.I32(st + (size_t)j * 4) != v) {
                        sf.WriteIntAt(st, j, v);
                        res.changes++;
                    }
                }
            }
            did = true;
        } else if (op == "addArmor") {
            if (f.size() != 2) return fail("addArmor 参数错误");
            std::string id = f[1];
            if (!ValidArmorId(id)) return fail("防具 ID 无效");
            size_t ns = 0;
            uint32_t nn = 0;
            if (!sf.StringArray(GearKey("Armor", "Name").c_str(), &ns, &nn))
                return fail("存档缺少防具字段");
            for (uint32_t i = 0; i < nn; i++)
                if (sf.StringAt(ns, i) == id) return fail("已经拥有这件防具");
            int last = LastUsedIn(sf, ns, nn);
            uint32_t j = (uint32_t)(last + 1);
            if (j >= nn) return fail("防具栏已满");
            sf.WriteStringAt(ns, j, id);
            res.changes++;
            did = true;
        } else if (op == "setArmor") {
            if (f.size() != 3) return fail("setArmor 参数错误");
            int slot = 0;
            if (!parse_i(f, 1, &slot) || !ValidArmorId(f[2])) return fail("setArmor 参数错误");
            std::string nid = f[2];
            size_t ns = 0;
            uint32_t nn = 0;
            if (!sf.StringArray(GearKey("Armor", "Name").c_str(), &ns, &nn))
                return fail("存档缺少防具字段");
            int last = LastUsedIn(sf, ns, nn);
            if (slot < 0 || (uint32_t)slot >= nn || slot > last || sf.StringAt(ns, (uint32_t)slot).empty())
                return fail("防具槽为空或索引无效");
            for (uint32_t i = 0; i < nn; i++)
                if ((int)i != slot && sf.StringAt(ns, i) == nid)
                    return fail("已经拥有这件防具，不能重复设置");
            if (sf.StringAt(ns, (uint32_t)slot) != nid) {
                sf.WriteStringAt(ns, (uint32_t)slot, nid);
                res.changes++;
                did = true;
            }
        } else if (op == "tower") {
            if (f.size() != 3) return fail("tower 参数错误");
            int n = 0;
            bool on = false;
            if (!parse_i(f, 1, &n) || n < 1 || n > 15 || !ParseBoolStrict(f[2], &on))
                return fail("tower 参数错误");
            std::string ka, ko, kv;
            TowerKeysFor(n, &ka, &ko, &kv);
            int32_t act = 0, open = 0, visit = 0;
            if (!sf.GetInt(ka.c_str(), T_BOOL, &act) || !sf.GetInt(ko.c_str(), T_BOOL, &open))
                return fail("该存档没有天空之塔字段");
            bool hasVisit = sf.GetInt(kv.c_str(), T_BOOL, &visit);
            if (n == 1 && act == 1 && !on) return fail("监视堡垒是剧情推进的塔，不能关闭");
            int32_t na = on ? 1 : 0, no = on ? 1 : 0;
            if (act != na) {
                sf.SetInt(ka.c_str(), T_BOOL, na);
                res.changes++;
                did = true;
            }
            if (open != no) {
                sf.SetInt(ko.c_str(), T_BOOL, no);
                res.changes++;
                did = true;
            }
            if (on && hasVisit && visit != 1) {
                sf.SetInt(kv.c_str(), T_BOOL, 1);
                res.changes++;
                did = true;
            }
        } else {
            return fail(std::string("未知操作：") + op);
        }

        if (did) res.fields++;
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return true;
}

// Applies base form edits + extended ops + repair on the same in-memory save and writes once.
inline ApplyResult ApplyWithOpsPath(const std::string &path, const std::map<std::string, double> &values,
                                    const std::string &ops, bool repair) {
    ApplyResult res;
    std::vector<uint8_t> bytes;
    if (!ReadWholeFile(path, &bytes, &res.error)) return res;
    SaveFile sf;
    sf.data = bytes;
    if (!sf.Parse(&res.error)) return res;
    if (!ApplyEdits(sf, values, repair, res)) return res;
    if (!ApplyOpsToSave(sf, ops, res)) return res;
    if (res.changes > 0) {
        if (!WriteAtomic(path, sf.data, &res.error)) return res;
    }
    res.ok = true;
    return res;
}

}  // namespace totk_save