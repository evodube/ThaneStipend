#!/usr/bin/env python3
# Thane Stipend - a weekly stipend by courier for every hold where you're Thane, in Skyrim Special Edition.
# Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).

"""Generates ThaneStipend.esp (ESL-flagged, no scripts: ThaneStipend.dll does the work) and src/EspIds.h.

Records:
  BOOK  TS_Letter<Jarl>  - one letter per Jarl, the note the courier brings with the gold. Each hold has its
                           Imperial-side and Stormcloak-side Jarl (Haafingar only Elisif): the DLL sends the letter of
                           whichever one rules the hold right now (Skyrim.esm's GovRuling faction).

The hold table (Skyrim.esm's Jarls, as placed in the world, and the thane flags on FavorJarlsMakeFriends) is written to
src/EspIds.h too, so the DLL and the plugin never disagree.

Usage: python3 tools/make_esp.py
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

# fmt: (key, letter title, signature, text). The courier brings the gold with it: the letters never name an amount.
LETTERS = {
    "Balgruuf": ("Letter from Jarl Balgruuf", "Balgruuf the Greater, Jarl of Whiterun",
        "Proventus tells me I'm to sign this. For once I'm glad to.\n\n"
        "Whiterun has had a good deal to thank you for, and a Jarl who forgets his debts doesn't stay Jarl for long. "
        "The courier carries your stipend as Thane of this hold.\n\n"
        "Spend it on something sharp or something warm. And if you're near Dragonsreach, there's a seat at my table."),
    "Vignar": ("Letter from Jarl Vignar", "Vignar Gray-Mane, Jarl of Whiterun",
        "Whiterun is a Nord city again, and you helped keep it that way.\n\n"
        "The Gray-Manes pay their debts, and so does this hold. The courier has your stipend as Thane. "
        "Spend it on good mead and better steel, and give the Battle-Borns my regards when you pass their farm."),
    "Elisif": ("Letter from Jarl Elisif", "Elisif the Fair, Jarl of Solitude",
        "Falk insists a stipend is a matter for the treasury and not for letters. I wanted you to have a note from me all the same.\n\n"
        "Solitude stands because of people like you. Please accept this, with my gratitude, as Thane of Haafingar. "
        "And do visit the Blue Palace when you are in the city. The court is far less dull when you are in it."),
    "Brunwulf": ("Letter from Jarl Brunwulf", "Brunwulf Free-Winter, Jarl of Windhelm",
        "The Gray Quarter has new roofs this season, and Windhelm a quieter heart than it had. Some of that is your doing.\n\n"
        "The courier carries your stipend as Thane of Eastmarch, and with it the thanks of every Dunmer and Nord "
        "in this city who sleeps a little easier."),
    "Ulfric": ("Letter from Jarl Ulfric", "Ulfric Stormcloak, Jarl of Windhelm",
        "Skyrim remembers those who stand with her. Windhelm counts you among them.\n\n"
        "Your stipend as Thane of Eastmarch is small beside what you've given this hold, but it is given freely. "
        "Keep your blade ready. Talos guide you."),
    "Maven": ("Letter from Jarl Maven", "Maven Black-Briar, Jarl of Riften",
        "Riften looks after its friends, and you have been a useful one.\n\n"
        "Consider this stipend a token of my regard for the Thane of the Rift. Spend it in the Rift, where it can do some good. "
        "I'll know if you don't."),
    "Laila": ("Letter from Jarl Laila", "Laila Law-Giver, Jarl of Riften",
        "I wanted to write this myself rather than leave it to Anuriel.\n\n"
        "Riften is better for having you as its Thane, and the courier carries the stipend that is yours by right. "
        "When you are next in the city, come and tell me honestly how the Rift fares. Few people do."),
    "Igmund": ("Letter from Jarl Igmund", "Igmund, Jarl of Markarth",
        "The Reach has a long memory for wrongs. I would like it to have one for kindness as well.\n\n"
        "The courier carries your stipend as Thane of the Reach, paid in good Markarth silver. "
        "Watch the roads. The Forsworn do not care whose Thane you are."),
    "Thongvor": ("Letter from Jarl Thongvor", "Thongvor Silver-Blood, Jarl of Markarth",
        "The Silver-Bloods built this city, and I mean to keep it standing. You've done your part.\n\n"
        "Your stipend as Thane of the Reach rides with the courier. Spend it in Markarth. "
        "Most of the shops are ours anyway."),
    "Siddgeir": ("Letter from Jarl Siddgeir", "Siddgeir, Jarl of Falkreath",
        "Nenya tells me the hold owes you a stipend as Thane of Falkreath, so here it is.\n\n"
        "Try not to spend it all at Dead Man's Drink in one night. Then again, I would."),
    "Dengeir": ("Letter from Jarl Dengeir", "Dengeir of Stuhn, Jarl of Falkreath",
        "Falkreath is quiet again, and quiet suits an old man.\n\n"
        "The courier has your stipend as Thane. Mind the Imperials on the roads, and keep your eyes open. "
        "There's more going on in this hold than most folk see."),
    "Idgrod": ("Letter from Jarl Idgrod", "Idgrod Ravencrone, Jarl of Morthal",
        "I saw this letter in a dream before I wrote it, so perhaps you already know what it says.\n\n"
        "Hjaalmarch is kind to those who are kind to it. The courier carries your stipend as Thane. "
        "Mind the mists on the road home."),
    "Sorli": ("Letter from Jarl Sorli", "Sorli the Builder, Jarl of Morthal",
        "I'm better with a saw than a quill, so I'll keep this short.\n\n"
        "Morthal owes its Thane, and we pay what we owe. The courier has your stipend. "
        "Come by the longhouse sometime. There's always something that needs mending."),
    "Brina": ("Letter from Jarl Brina", "Brina Merilis, Jarl of Dawnstar",
        "The Pale is under the Empire's protection now, and the Empire's friends are its friends.\n\n"
        "The courier carries your stipend as Thane of the Pale, paid on time, as everything in Dawnstar now is."),
    "Skald": ("Letter from Jarl Skald", "Skald the Elder, Jarl of Dawnstar",
        "There are few in the Pale worth trusting these days. You're one of them.\n\n"
        "Take your stipend as Thane with my thanks, and keep a sharp eye out for Imperial spies. "
        "They're everywhere, mark my words."),
    "Kraldar": ("Letter from Jarl Kraldar", "Kraldar, Jarl of Winterhold",
        "Winterhold was once the seat of a kingdom. We are fewer now, but not poorer in gratitude.\n\n"
        "The courier carries your stipend as Thane of Winterhold, with my thanks."),
    "Korir": ("Letter from Jarl Korir", "Korir, Jarl of Winterhold",
        "Winterhold isn't what it was, and I'll not pretend this stipend is much.\n\n"
        "But it's honest coin from an honest hold, and it's yours, Thane. "
        "Keep clear of the College if you know what's good for you."),
}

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


def sub(tag, data):
    return tag.encode() + struct.pack("<H", len(data)) + data


def zstr(s):
    return s.encode("cp1252") + b"\0"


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
    return "<font face='$HandwrittenFont'>\n\nThane,\n\n" + body + "\n\n" + signature + "\n</font>"


def book(key):
    title, signature, body = LETTERS[key]
    # DATA: flags u8 (0), type u8 (0), 2 pad, teaches (-1: nothing), value, weight
    data = bytes([0, 0, 0, 0]) + i32(-1) + u32(0) + f32(0.0)
    p = (sub("EDID", zstr(f"TS_Letter{key}")) + sub("OBND", b"\0" * 12) + sub("FULL", zstr(title)) +
         sub("MODL", zstr(NOTE_MODEL)) + sub("MODT", NOTE_MODT) + sub("DESC", zstr(letter_text(body, signature))) +
         sub("YNAM", u32(NOTE_YNAM)) + sub("KSIZ", u32(1)) + sub("KWDA", u32(KW_VENDOR_BOOK)) +
         sub("DATA", data) + sub("INAM", u32(NOTE_INAM)) + sub("CNAM", u32(0)))
    return rec("BOOK", f"Letter{key}", p)


def main():
    books = b"".join(book(k) for k in LETTERS)
    body = group("BOOK", books)
    hedr = struct.pack("<fiI", 1.70, COUNT, max(IDS.values()) + 1)
    tes4 = (sub("HEDR", hedr) + sub("CNAM", zstr("evodube")) +
            sub("SNAM", zstr("Thane Stipend - a weekly stipend by courier from every hold where you're Thane (needs ThaneStipend.dll)")) +
            sub("MAST", zstr("Skyrim.esm")) + sub("DATA", b"\0" * 8))
    esp = record("TES4", 0, tes4, flags=0x200) + body  # 0x200 = ESL (light plugin)
    open(os.path.join(ROOT, PLUGIN), "wb").write(esp)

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
          "\t\tconst char* name;    // as signed in messages and the menu",
          "\t\tRE::FormID  ref;     // Skyrim.esm: the Jarl's reference",
          "\t\tRE::FormID  letter;  // ThaneStipend.esp: their letter",
          "\t};",
          "",
          "\tstruct Hold",
          "\t{",
          "\t\tconst char* key;       // ThaneStipend.ini and the co-save",
          "\t\tconst char* name;      // \"Your stipend from the Rift...\"",
          "\t\tconst char* title;     // the menu",
          "\t\tbool        majorHold; // the five major holds pay the major stipend",
          "\t\tconst char* impFlag;   // FavorJarlsMakeFriendsScript property: Thane under the Imperial-side Jarl",
          "\t\tconst char* sonsFlag;  // ... under the Stormcloak-side Jarl",
          "\t\tJarl        imp;",
          "\t\tJarl        sons;      // ref 0: the hold has only the one Jarl",
          "\t};",
          "",
          f"\tinline constexpr std::size_t kHoldCount = {len(HOLDS)};",
          "\tinline constexpr std::array<Hold, kHoldCount> kHolds{ {"]
    names = {k: v[1].split(",")[0] for k, v in LETTERS.items()}
    for key, name, title, major, flag, imp, sons in HOLDS:
        jarl = lambda j: (f'{{ "{names[j[0]]}", 0x{j[1]:06X}, kLetter{j[0]} }}' if j else '{ "", 0, 0 }')
        L.append(f'\t\t{{ "{key}", "{name}", "{title}", {"true" if major else "false"}, "{flag}ImpGetOutofJail", '
                 f'"{flag}SonsGetOutofJail", {jarl(imp)}, {jarl(sons)} }},')
    L += ["\t} };", "}", ""]
    open(os.path.join(ROOT, "src", "EspIds.h"), "w").write("\n".join(L))
    print(f"wrote {PLUGIN} ({len(esp)} bytes, {COUNT} records and groups) and src/EspIds.h")


if __name__ == "__main__":
    main()
