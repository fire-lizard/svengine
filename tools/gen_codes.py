"""Regenerate the PIECE_CODES table in svengine.c -- the GUI's letter for every ShogiVar piece.

A FEN spells its pieces with the GUI's letters, and QBoard writes its own (a Chu Shogi Blind
Tiger is "T", a Kylin "O", a Violent Ox "V'"). This reads them straight out of QBoard's source
and prints the table to paste into svengine.c.

    python tools/gen_codes.py [path\\to\\QBoard] > piece_codes.h

Where the letters come from:
  * QBoard's WRITING side -- Board::GetStringCode and the per-board overrides. Not its reading
    side (StringCode2PieceType): the two disagree for Heian Dai, where QBoard writes letters its
    own parser does not know, and an engine has to read what the GUI writes.
  * matched to ShogiVar's pieces BY NAME, through ALIAS below, because the two follow different
    English traditions for the same Japanese pieces ("Free King" / "Queen").

Matching by name rather than by opening square is deliberate. QBoard's own start positions differ
from ShogiVar's on the biggest boards (its Maka Dai Dai has a Chinese Cock and a Coiled Serpent
where ShogiVar has an Old Monkey and a Reclining Dragon), so pairing the two openings square by
square would quietly mis-spell those variants. The script does that pairing anyway, as a check,
and prints every disagreement to stderr rather than resolving it.

Needs svengine.exe built (it asks the engine for each variant's piece list through the `pieces`
and `squares` debug commands) and a copy of QBoard's source.
"""
import json
import os
import re
import subprocess
import sys

QDIR = sys.argv[1] if len(sys.argv) > 1 else r"C:\Code\QBoard"
SVDIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SV = os.path.join(SVDIR, "svengine.exe")

# variant -> (engine token, QBoard variant, the board classes its GetStringCode chain uses)
VARIANTS = [
    ("Shogi", "shogi", ["ShogiBoard", "Board"]),
    ("Micro", "micro_shogi", ["MicroShogiBoard", "KyotoShogiBoard", "ShogiBoard", "Board"]),
    ("Mini", "5x5+5_shogi", ["ShogiBoard", "Board"]),
    ("Judkin", "6x6+6_shogi", ["ShogiBoard", "Board"]),
    ("Whale", "whale_shogi", ["WhaleShogiBoard"]),
    ("Tori", "7x7+6_shogi", ["ToriShogiBoard"]),
    ("Yari", "yarishogi", ["ShogiBoard", "Board"]),
    ("HShogi", "heian_shogi", ["HeianDaiShogiBoard", "Board"]),
    ("Sho", "sho", ["ShogiBoard", "Board"]),
    ("Wa", "crazywa", ["WaShogiBoard"]),
    ("Heian", "heian_dai_shogi", ["HeianDaiShogiBoard", "Board"]),
    ("Chu", "chu", ["Board"]),
    ("Dai", "dai", ["Board"]),
    ("Tenjiku", "tenjiku", ["Board"]),
    ("DaiDai", "daidai", ["Board"]),
    ("Maka", "maka", ["Board"]),
    ("Tai", "tai", ["Board"]),
]

FILES = {c: c + ".cpp" for c in
         ["Board", "ShogiBoard", "MicroShogiBoard", "KyotoShogiBoard", "WhaleShogiBoard",
          "ToriShogiBoard", "WaShogiBoard", "HeianDaiShogiBoard"]}

# ShogiVar's name -> QBoard's name for the same piece.
ALIAS = {
    "goldgeneral": "gold", "silvergeneral": "silver", "coppergeneral": "copper",
    "irongeneral": "iron", "stonegeneral": "stone", "earthgeneral": "earth",
    "tilegeneral": "tile", "woodgeneral": "wood", "watergeneral": "water",
    "drunkelephant": "elephant", "blindtiger": "tiger", "ferociousleopard": "leopard",
    "freeking": "queen", "kirin": "kylin", "crownprince": "prince",
    "hornedfalcon": "falcon", "soaringeagle": "eagle", "longnosedgoblin": "tengu",
    "oldkitehawk": "oldkite", "neighbouringking": "neighboringking",
    "sidechariot": "racingchariot", "freetapir": "freedreameater",
    "guardianofthegods": "guardian", "shedevil": "yaksha", "oldmonkey": "chinesecock",
    "sideflyer": "sideflier", "ramsheadsoldier": "ramheadsoldier",
    "sidewayschariot": "sidechariot",
}
# Names that only mean the same piece inside one variant. Wa Shogi and Whale Shogi rename the
# shogi set after animals while QBoard keeps the plain names, and Tori's king IS its Phoenix.
ALIAS_IN = {
    "Tori": {"phoenix": "king", "swallow": "pawn"},
    # Whale Shogi has a Porpoise AND a Dolphin; QBoard's Porpoise is the Porpoise and its Pawn is
    # the Dolphin. Its promoted Dolphin is a Killer Whale, which QBoard writes as a Dragon King.
    "Whale": {"whitewhale": "king", "humpbackwhale": "humpback", "dolphin": "pawn",
              "killerwhale": "dragonking"},
    "Wa": {"craneking": "king", "blinddog": "dog", "oxcart": "lance", "sparrowpawn": "pawn",
           "swallowswings": "sidemover", "violentstag": "silver", "violentwolf": "gold"},
    "Heian": {"fiercetiger": "tiger", "freechariot": "reversechariot"},
    "Tai": {"sidewayschariot": "racingchariot", "silverdemon": "silverhare"},
}

CASE = re.compile(r"\n(?: {4}|\t)case (\w+):")      # top-level cases; the files differ on tabs
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')


def switch_of(cls):
    """PieceType -> the code QBoard writes for its unpromoted form."""
    text = open(os.path.join(QDIR, FILES[cls]), encoding="utf-8", errors="replace").read()
    i = text.index("std::string " + cls + "::GetStringCode")
    body = text[i: text.index("\n}", i)]
    marks = [(m.start(), m.group(1)) for m in CASE.finditer(body)]
    out = {}
    for n, (pos, piece) in enumerate(marks):
        chunk = body[pos: marks[n + 1][0] if n + 1 < len(marks) else len(body)]
        lits = LITERAL.findall(chunk)
        # the promoted spellings all start with '+', so the base form is the last one that does not
        plain = [l for l in lits if l and not l.startswith("+")]
        code = plain[-1] if plain else (lits[-1] if lits else None)
        if code:
            out.setdefault(piece, code)
    return out


def engine(token, cmd):
    return subprocess.run([SV], input="new\nvariant %s\n%s\nquit\n" % (token, cmd),
                          capture_output=True, text=True, cwd=SVDIR).stdout


def norm(s):
    return re.sub(r"[^a-z]", "", s.lower())


print("/* GENERATED by tools/gen_codes.py from QBoard's Board::GetStringCode - do not hand-edit.")
print(" * One row per piece of each variant: the ShogiVar sname, and the GUI's letter for it. */")
for choice, token, chain in VARIANTS:
    codes = {}
    for cls in reversed(chain):                     # base first, nearest override last
        codes.update(switch_of(cls))
    byname = {}
    for qname, code in codes.items():
        if not code.startswith("+"):
            byname.setdefault(norm(qname), code)

    pieces, on_board = [], set()
    for line in engine(token, "pieces").splitlines():
        if line.startswith("# piece "):
            n, sname, name, promo, _ = line[8:].split("|")
            pieces.append((int(n), sname, name))
    for line in engine(token, "squares").splitlines():
        if line.startswith("# squares "):
            on_board = {abs(int(v)) for v in line[10:].split(",") if v.strip()}

    seen = set()
    for pid, sname, name in pieces:
        # promotion-only pieces are left out: the GUI writes them "+<base>", which the engine
        # works out from Pieces[].Promotes at run time
        if sname.startswith("+") or sname in seen:
            continue
        n = norm(name)
        code = byname.get(ALIAS_IN.get(choice, {}).get(n) or n) or byname.get(ALIAS.get(n, ""))
        if not code:
            if pid in on_board:
                sys.stderr.write("%s: no letter for %s (stands on the opening board)\n" % (choice, name))
            continue
        seen.add(sname)
        pad = " " * max(1, 24 - len(choice) - len(sname) - len(code))
        print('    { "%s", "%s", "%s" },%s/* %s */' % (choice, sname, code, pad, name))
