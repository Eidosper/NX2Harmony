# Builds rawfile/save_editor_data.json from the intermediate files produced by extract_to_work.ps1.
# Usage: python make_save_editor_data.py <extracted_dir> <out.json>
import json
import os
import sys


def read_tsv(path):
    out = {}
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            parts = line.rstrip("\n").split("\t", 1)
            if len(parts) == 2 and parts[0]:
                out[parts[0]] = parts[1]
    return out


def ids(rows):
    return [r["ActorName"] for r in rows if r.get("ActorName")]


def main():
    if len(sys.argv) != 3:
        print("usage: make_save_editor_data.py <extracted_dir> <out.json>")
        return 2
    src, out_path = sys.argv[1:3]
    en = read_tsv(os.path.join(src, "item_names.tsv"))
    cn = read_tsv(os.path.join(src, "item_names_cnzh.tsv"))
    names = {}
    for k, v in en.items():
        names[k] = cn.get(k) or v
    for k, v in cn.items():
        if k not in names:
            names[k] = v

    with open(os.path.join(src, "pouch_catalog.json"), "r", encoding="utf-8-sig") as f:
        catalog = json.load(f)
    with open(os.path.join(src, "SharpInfo.json"), "r", encoding="utf-8-sig") as f:
        sharp_raw = json.load(f)
    with open(os.path.join(src, "fuse_parts.json"), "r", encoding="utf-8-sig") as f:
        parts_raw = json.load(f)
    with open(os.path.join(src, "PouchActorInfo.json"), "r", encoding="utf-8-sig") as f:
        pai = json.load(f)
    armor_info_path = os.path.join(src, "armor_info.json")
    armor_info = {}
    if os.path.exists(armor_info_path):
        with open(armor_info_path, "r", encoding="utf-8-sig") as f:
            armor_info = json.load(f)

    weapons = sharp_raw.get("SharpInfoList", [])
    bows = sharp_raw.get("SharpInfoBowList", [])
    shields = sharp_raw.get("SharpInfoShieldList", [])
    sharp = {
        "Weapon": ids(weapons),
        "Bow": ids(bows),
        "Shield": ids(shields),
        "NoLongThrow": ids([r for r in weapons if not r.get("LongThrow")]),
        "FiveWay": ids([r for r in bows if r.get("FiveWay")]),
    }

    fuse_max = {}
    for r in sorted(pai, key=lambda x: x.get("__RowId", "")):
        if r.get("PouchCategory") == "Weapon" and r.get("MaxRecordExtraLife") is not None:
            fuse_max[r["__RowId"]] = int(r["MaxRecordExtraLife"])

    fuse_parts = {k: (cn.get(k) or v) for k, v in parts_raw.items()}

    out = {
        "version": 1,
        "gameVersion": "1.4.3",
        "names": names,
        "catalog": catalog,
        "sharp": sharp,
        "fuseParts": fuse_parts,
        "fuseMax": fuse_max,
        "armorInfo": armor_info,
    }
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")
    counts = {k: len(v) for k, v in catalog.items()}
    print("wrote", out_path)
    print("  names", len(names), "fuseParts", len(fuse_parts), "fuseMax", len(fuse_max))
    print("  catalog", counts)
    print("  sharp", {k: len(v) for k, v in sharp.items()})
    if armor_info:
        ranks = {}
        for m in armor_info.values():
            ranks[m.get("rank", 1)] = ranks.get(m.get("rank", 1), 0) + 1
        print("  armorInfo", len(armor_info), "ranks", dict(sorted(ranks.items())),
              "unknownDef", sum(1 for m in armor_info.values() if m.get("def", -1) < 0))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())