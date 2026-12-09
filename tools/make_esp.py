#!/usr/bin/env python3
# Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
# Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).

"""Generates ThaneStipend.esp (ESL-flagged, no scripts: ThaneStipend.dll does the work) and src/EspIds.h, and the
translated plugins letters/<language>/ThaneStipend.esp (the letters' text from translations/<language>.txt; the FOMOD
installer puts the one chosen over the English one).

Records:
  BOOK  TS_Letter<Jarl>  - one letter per Jarl, the note the courier brings with the gold. Each hold has its
                           Imperial-side and Stormcloak-side Jarl (Haafingar only Elisif): the DLL sends the letter of
                           whichever one rules the hold right now (Skyrim.esm's GovRuling faction).

The hold table (Skyrim.esm's Jarls, as placed in the world, and the thane flags on FavorJarlsMakeFriends) is written to
src/EspIds.h too, so the DLL and the plugin never disagree.

Usage: python3 tools/make_esp.py              (English + every translation)
       python3 tools/make_esp.py --lang german (that one only)
"""
import os, struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLUGIN = "ThaneStipend.esp"
M = 0x01000000  # one master (Skyrim.esm): our records are 01xxxxxx in the file

# The look of the game's own courier letters (Skyrim.esm WIDBAssassinLetter): Note01, HighPolyNote, ITMNoteUp
NOTE_MODEL = "Clutter\\Books\\Note01.nif"
NOTE_MODT = bytes.fromhex("0200000002000000000000007f86450d64647300b5139f09ad43553b64647300b5139f09")
NOTE_INAM = 0x00097788       # HighPolyNote
NOTE_YNAM = 0x000C7A54       # ITMNoteUp
KW_VENDOR_BOOK = 0x000937A2  # VendorItemBook

# The Jarls whose letters the plugin holds, in record order (their texts: translations/<language>.txt, letter.* keys)
LETTERS = ["Balgruuf", "Vignar", "Elisif", "Brunwulf", "Ulfric", "Maven", "Laila", "Igmund", "Thongvor", "Siddgeir",
           "Dengeir", "Idgrod", "Sorli", "Brina", "Skald", "Kraldar", "Korir"]


def read_translation(lang):
    """translations/<lang>.txt: "key = value" lines (UTF-8, # notes, \\n a new line); missing keys come from English."""
    def load(name):
        d = {}
        path = os.path.join(ROOT, "translations", f"{name}.txt")
        for line in open(path, encoding="utf-8-sig"):
            line = line.rstrip("\r\n")
            if not line.strip() or line.lstrip().startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip().replace("\\n", "\n")
        return d
    eng = load("english")
    return {**eng, **(load(lang) if lang != "english" else {})}


# fmt: (key, name in messages, name in the menu, major hold, thane flag prefix on FavorJarlsMakeFriendsScript,
#       Imperial-side Jarl (letter key, Skyrim.esm reference), Stormcloak-side Jarl (letter key, reference) or None)
# The flags (<prefix>ImpGetOutofJail / <prefix>SonsGetOutofJail): 0 not Thane, 1 Thane, 2 Thane who used the bounty
# pardon. The game sets the Imp one when the Jarl naming you is in GovImperial, else the Sons one (GetOutofJailCard).
HOLDS = [
    ("Whiterun", "Whiterun", "Whiterun Hold", True, "Whiterun", ("Balgruuf", 0x01A677), ("Vignar", 0x01A6A1)),
    ("Haafingar", "Haafingar", "Haafingar", True, "Haafingar", ("Elisif", 0x0198C1), None),
    ("Eastmarch", "Eastmarch", "Eastmarch", True, "Eastmarch", ("Brunwulf", 0x01B117), ("Ulfric", 0x01B131)),
    ("Rift", "the Rift", "The Rift", True, "Rift", ("Maven", 0x019DD1), ("Laila", 0x019DEA)),
    ("Reach", "the Reach", "The Reach", True, "Reach", ("Igmund", 0x019903), ("Thongvor", 0x0198E3)),
    ("Falkreath", "Falkreath", "Falkreath Hold", False, "Falkreath", ("Siddgeir", 0x019822), ("Dengeir", 0x01981B)),
    ("Hjaalmarch", "Hjaalmarch", "Hjaalmarch", False, "Hjaalmarch", ("Idgrod", 0x01AA66), ("Sorli", 0x01AA57)),
    ("Pale", "the Pale", "The Pale", False, "Pale", ("Brina", 0x01A6B8), ("Skald", 0x01A6C0)),
    ("Winterhold", "Winterhold", "Winterhold", False, "Winterhold", ("Kraldar", 0x01C190), ("Korir", 0x01C1B5)),
]

IDS = {f"Letter{k}": 0x800 + i for i, k in enumerate(LETTERS)}
assert len(set(IDS.values())) == len(IDS)
for h in HOLDS:
    for j in (h[5], h[6]):
        assert j is None or j[0] in LETTERS, j
TEXT = {}  # the language being built (main)


def sub(tag, data):
    return tag.encode() + struct.pack("<H", len(data)) + data


def zstr(s):
    # UTF-8: the game reads plugin text as UTF-8 first (any language), falling back to the language's old code page
    return s.encode("utf-8") + b"\0"


def u32(v): return struct.pack("<I", v)
def i32(v): return struct.pack("<i", v)
def f32(v): return struct.pack("<f", v)


COUNT = 0  # records and groups, for HEDR


def record(tag, formid, payload, flags=0):
    return tag.encode() + struct.pack("<IIIHHHH", len(payload), flags, formid, 0, 0, 44, 0) + payload


def rec(tag, name, payload, flags=0):
    global COUNT
    COUNT += 1
    return record(tag, M | IDS[name], payload, flags)


def group(label, payload, gtype=0):
    global COUNT
    COUNT += 1
    return b"GRUP" + struct.pack("<I4siHHI", 24 + len(payload), label.encode(), gtype, 0, 0, 0) + payload


def letter_text(body, signature):
    # the game's handwritten letters: $HandwrittenFont, blank lines between paragraphs
    return "<font face='$HandwrittenFont'>\n\n" + TEXT["letter.greeting"] + "\n\n" + body + "\n\n" + signature + "\n</font>"


def book(key):
    title, signature, body = (TEXT[f"letter.{key}.{k}"] for k in ("title", "signature", "body"))
    # DATA: flags u8 (0), type u8 (0), 2 pad, teaches (-1: nothing), value, weight
    data = bytes([0, 0, 0, 0]) + i32(-1) + u32(0) + f32(0.0)
    p = (sub("EDID", zstr(f"TS_Letter{key}")) + sub("OBND", b"\0" * 12) + sub("FULL", zstr(title)) +
         sub("MODL", zstr(NOTE_MODEL)) + sub("MODT", NOTE_MODT) + sub("DESC", zstr(letter_text(body, signature))) +
         sub("YNAM", u32(NOTE_YNAM)) + sub("KSIZ", u32(1)) + sub("KWDA", u32(KW_VENDOR_BOOK)) +
         sub("DATA", data) + sub("INAM", u32(NOTE_INAM)) + sub("CNAM", u32(0)))
    return rec("BOOK", f"Letter{key}", p)


def build(lang, out):
    global COUNT, TEXT
    COUNT = 0
    TEXT = read_translation(lang)
    books = b"".join(book(k) for k in LETTERS)
    body = group("BOOK", books)
    hedr = struct.pack("<fiI", 1.70, COUNT, max(IDS.values()) + 1)
    tes4 = (sub("HEDR", hedr) + sub("CNAM", zstr("evodube")) +
            sub("SNAM", zstr("Thane Stipend - a weekly stipend by courier from every hold where you're Thane (needs ThaneStipend.dll)")) +
            sub("MAST", zstr("Skyrim.esm")) + sub("DATA", b"\0" * 8))
    esp = record("TES4", 0, tes4, flags=0x200) + body  # 0x200 = ESL (light plugin)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    open(out, "wb").write(esp)
    return esp


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--lang", help="build only this language's ThaneStipend.esp (into letters/<lang>/)")
    a = ap.parse_args()
    langs = sorted(f[:-4] for f in os.listdir(os.path.join(ROOT, "translations")) if f.endswith(".txt") and f != "english.txt")
    for lang in ([a.lang] if a.lang else langs):
        if lang != "english":
            esp = build(lang, os.path.join(ROOT, "letters", lang, PLUGIN))
            print(f"wrote letters/{lang}/{PLUGIN} ({len(esp)} bytes)")
    if a.lang:
        return
    esp = build("english", os.path.join(ROOT, PLUGIN))

    L = ["// Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.",
         "// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).", "#pragma once",
         "// Generated by tools/make_esp.py - keep in sync with ThaneStipend.esp.", "",
         "namespace EspIds", "{", f'\tinline constexpr const char* kPlugin = "{PLUGIN}";']
    for k, v in IDS.items():
        L.append(f"\tinline constexpr RE::FormID k{k} = 0x{v:X};")
    L += ["",
          "\t// Skyrim.esm",
          "\tinline constexpr RE::FormID kFavorJarlsMakeFriends = 0x087E24;  // FavorJarlsMakeFriendsScript: the thane flags",
          "\tinline constexpr RE::FormID kWICourier = 0x039F82;              // WICourierScript.addItemToContainer",
          "\tinline constexpr RE::FormID kWICourierContainer = 0x039FB9;     // WICourierContainerRef: what the courier carries",
          "\tinline constexpr RE::FormID kWICourierItemCount = 0x039FBB;     // WICourierItemCount: deliveries waiting (> 0 sends him)",
          "\tinline constexpr RE::FormID kGovRuling = 0x03662A;              // the court that rules its hold right now",
          "\tinline constexpr RE::FormID kGold = 0x00000F;                   // Gold001",
          "",
          "\tstruct Jarl",
          "\t{",
          "\t\tconst char* key;     // Translations: jarl.<key>; ThaneStipend.esp: TS_Letter<key>",
          "\t\tconst char* name;    // English, for the log",
          "\t\tRE::FormID  ref;     // Skyrim.esm: the Jarl's reference",
          "\t\tRE::FormID  letter;  // ThaneStipend.esp: their letter",
          "\t};",
          "",
          "\tstruct Hold",
          "\t{",
          "\t\tconst char* key;       // the co-save; Translations: hold.<key>.name / .title",
          "\t\tconst char* name;      // English, for the log",
          "\t\tconst char* title;     // English, for the log",
          "\t\tbool        majorHold; // the five major holds pay the major stipend",
          "\t\tconst char* impFlag;   // FavorJarlsMakeFriendsScript property: Thane under the Imperial-side Jarl",
          "\t\tconst char* sonsFlag;  // ... under the Stormcloak-side Jarl",
          "\t\tJarl        imp;",
          "\t\tJarl        sons;      // ref 0: the hold has only the one Jarl",
          "\t};",
          "",
          f"\tinline constexpr std::size_t kHoldCount = {len(HOLDS)};",
          "\tinline constexpr std::array<Hold, kHoldCount> kHolds{ {"]
    names = {k: TEXT[f"jarl.{k}"] for k in LETTERS}
    for key, name, title, major, flag, imp, sons in HOLDS:
        jarl = lambda j: (f'{{ "{j[0]}", "{names[j[0]]}", 0x{j[1]:06X}, kLetter{j[0]} }}' if j else '{ "", "", 0, 0 }')
        L.append(f'\t\t{{ "{key}", "{name}", "{title}", {"true" if major else "false"}, "{flag}ImpGetOutofJail", '
                 f'"{flag}SonsGetOutofJail", {jarl(imp)}, {jarl(sons)} }},')
    L += ["\t} };", "}", ""]
    open(os.path.join(ROOT, "src", "EspIds.h"), "w", newline="\n").write("\n".join(L))
    print(f"wrote {PLUGIN} ({len(esp)} bytes, {COUNT} records and groups) and src/EspIds.h")


if __name__ == "__main__":
    main()
