#!/usr/bin/env python3
"""fill_art.py TREE.txt OUT: give every game and folder the menu shows its art.

TREE.txt lists every file on the card (tools/pull_card.py). Art already made lives in sd/VMENU and
../to-card/VMENU; new art goes to OUT (normally ../to-card/VMENU, which install_card.sh copies).
  1. games named like a ranked list ("01. Gradius (USA)", "077 Wizards & Warriors (USA)") reuse the
     art of the same game without the number, when there is some
  2. the rest: libretro thumbnails (box/snap/title + the theme kinds), exact name, then fuzzy title
  3. folders get the art of the first game inside them that has some (Sega CD folders: their own)
  4. anything still missing a theme's kind gets an original title card (tools/title_card.py)"""
import os, re, sys, shutil, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fetch_art, theme_art

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KINDS = ("box", "snap", "title", "full", "sbox", "stkb", "stks", "meta")
SHOW = ('.md', '.gen', '.smd', '.sms', '.sg', '.32x', '.iso', '.nes', '.cue')
EXT_REPO = dict(fetch_art.SYSTEMS, **{".iso": fetch_art.SYSTEMS[".cue"], ".sg": fetch_art.SYSTEMS[".sms"]})


N, G = "Nintendo_-_Nintendo_Entertainment_System", "Sega_-_Mega_Drive_-_Genesis"
ALIASES = {      # card name (start) -> (libretro repo, thumbnail name) where no rule finds it
    "StarTropics II": (N, "Zoda's Revenge - Star Tropics II (1994-03)(Nintendo)(US)"),
    "Takahashi Meijin no Bouken Shima IV": (N, "Takahashi Meijin no Bouken Jima IV (1994-06-24)(Hudson)(JP)"),
    "Kyatto Ninden Teyandee": (N, "Cat Ninden Teyandee (1991-07-19)(Tecmo)(JP)"),
    "Pretty Soldier Sailor Moon": (G, "Bishoujo Senshi Sailor Moon (Japan)"),
    "Yuu Yuu Hakusho - Makyou Toitsusen": (G, "Yu Yu Hakusho - Makyou Toitsusen (Japan)"),
    "015 Yuu Yuu Hakusho - Makyou Toitsusen": (G, "Yu Yu Hakusho - Makyou Toitsusen (Japan)"),
}


# Menu rows that aren't files or folders but look art up by their own name (src/main.c art_path).
MENU_ROWS = ("Jukebox",)


def alias(name):
    return next((v for k, v in ALIASES.items() if name.startswith(k)), None)


def shown(paths):
    """{art name: (path, is_folder)} for every game file and folder the menu lists (list.c fs_shown)."""
    bydir = collections.defaultdict(list)
    for p in paths:
        d, f = p.rsplit('/', 1)
        bydir[d or '/'].append(f)
    out = {}
    for d, fs in bydir.items():
        cue = any(f.lower().endswith('.cue') for f in fs)
        for f in fs:
            e = os.path.splitext(f)[1].lower()
            if e in SHOW or (e == '.bin' and not cue):
                out.setdefault(os.path.splitext(f)[0], (d + '/' + f, False))
    for p in paths:
        parts = p.strip('/').split('/')
        for i in range(1, len(parts)):
            out.setdefault(parts[i - 1], ('/' + '/'.join(parts[:i]), True))
    return out


def main():
    tree, out = sys.argv[1], sys.argv[2]
    dirs = [os.path.join(HERE, "sd", "VMENU"), os.path.join(HERE, "..", "to-card", "VMENU"), out]
    paths = [l.rstrip('\n') for l in open(tree, encoding='utf-8') if l.strip()]
    items = shown(paths)

    def where(name):
        for d in dirs:
            if os.path.exists(os.path.join(d, "sbox", name + ".vma")) or \
               os.path.exists(os.path.join(d, "full", name + ".vma")):
                return d
        return None

    def copy_from(src_name, dst_name):
        d = where(src_name)
        if not d:
            return
        for k in KINDS:
            s = os.path.join(d, k, src_name + ".vma")
            if os.path.exists(s) and not os.path.exists(os.path.join(out, k, dst_name + ".vma")):
                os.makedirs(os.path.join(out, k), exist_ok=True)
                shutil.copyfile(s, os.path.join(out, k, dst_name + ".vma"))

    lb = theme_art.lb_meta()
    games = sorted(n for n, (p, f) in items.items() if not f and not where(n))
    print(f"{len(games)} games without art", flush=True)
    for n in games:
        bare = re.sub(r"^\d{1,3}\.?\s+", "", n)
        if bare != n and where(bare):
            copy_from(bare, n); print("reuse", n); continue
        path = items[n][0]
        repo = EXT_REPO.get(os.path.splitext(path)[1].lower(), theme_art.REPO)
        src = n
        if alias(n):
            repo, src = alias(n)
        fetch_art.do_game(src, repo, out, ("box", "snap", "title"), False)
        made = theme_art.do_game(src, out, lb, repo)
        if src != n:
            copy_from(src, n)
        print("fetch", n, made or "NOTHING", flush=True)

    # folders, deepest first, so a list folder can take a sub-folder's art
    folders = sorted((n for n, (p, f) in items.items() if f and not where(n)),
                     key=lambda n: -items[n][0].count('/'))
    for n in folders:
        top = items[n][0] + '/'
        inside = [p for p in paths if p.startswith(top)]
        cands = [os.path.splitext(p.rsplit('/', 1)[1])[0] for p in inside] + \
                [p[len(top):].split('/')[0] for p in inside if '/' in p[len(top):]]
        got = next((c for c in cands if c != n and where(c)), None)
        if got:
            copy_from(got, n); print("folder", n, "<-", got); continue
        if any(p.lower().endswith(('.cue', '.url')) for p in inside):     # a Sega CD game's folder
            repo = fetch_art.SYSTEMS[".cue"]
            fetch_art.do_game(n, repo, out, ("box", "snap", "title"), False)
            made = theme_art.do_game(n, out, lb, repo)
            print("fetch folder", n, made or "NOTHING", flush=True)
    # whatever is still without art, or without a kind a theme needs: an original title card
    import title_card
    need = ("sbox", "full", "stkb", "stks")
    for n, (p, is_folder) in sorted(items.items()):
        if n == "0 Visual Menu" and p.count('/') == 1:
            continue                                    # the menu itself, hidden at the root
        if all(any(os.path.exists(os.path.join(d, k, n + ".vma")) for d in dirs) for k in need):
            continue
        if not is_folder:                               # real art first: a screenshot or box under another name
            repo = EXT_REPO.get(os.path.splitext(p)[1].lower(), theme_art.REPO)
            src, repo = (alias(n)[1], alias(n)[0]) if alias(n) else (n, repo)
            got = theme_art.do_game(src, out, lb, repo)
            if src != n:
                copy_from(src, n)
            if got:
                print("real", n, got, flush=True)
            if all(any(os.path.exists(os.path.join(d, k, n + ".vma")) for d in dirs) for k in need):
                continue
        print("card", n, title_card.make(out, n, None if is_folder else p, dirs[:2]), flush=True)
    import menu_art                                     # Jukebox etc.: their own pictures
    title_card.card, keep = menu_art.jukebox, title_card.card
    for n in MENU_ROWS:
        print("menu row", n, title_card.make(out, n, None, dirs[:2]), flush=True)
    title_card.card = keep
    still = sorted(n for n in items if not where(n) and n not in ("/", "0 Visual Menu"))
    open(os.path.join(out, "..", "MISSING-ART.txt"), "w").write("\n".join(still) + "\n")
    print(f"STILL MISSING {len(still)}:", *still, sep="\n  ")


if __name__ == "__main__":
    main()
