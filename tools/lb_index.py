#!/usr/bin/env python3
"""lb_index.py METADATA.xml|Metadata.zip OUT.json: the LaunchBox games database, cut down to the
platforms on the card, with the pictures that can make menu art.

OUT.json = {"games": {DatabaseID: {"n": name, "p": platform, "y": year, "pub": publisher, "dev": developer,
            "alt": [[alt name, region], ...]}},
            "img": {DatabaseID: [[type, region, file name], ...]}}
Pictures live at https://images.launchbox-app.com/<file name>. (tools/keyart.py reads this.)"""
import json, sys, zipfile
import xml.etree.ElementTree as ET

PLATFORMS = {"Sega Genesis", "Sega CD", "Sega 32X", "Sega Master System", "Nintendo Entertainment System",
             "Nintendo Famicom Disk System"}
TYPES = {"Fanart - Background", "Box - Front", "Box - Front - Reconstructed", "Poster",
         "Advertisement Flyer - Front", "Clear Logo"}


def main():
    src, out = sys.argv[1], sys.argv[2]
    f = zipfile.ZipFile(src).open("Metadata.xml") if src.endswith(".zip") else open(src, "rb")
    games, alts, imgs = {}, {}, {}
    for ev, el in ET.iterparse(f):
        if el.tag == "Game":
            p = el.findtext("Platform")
            if p in PLATFORMS:
                games[el.findtext("DatabaseID")] = {
                    "n": el.findtext("Name"), "p": p, "y": (el.findtext("ReleaseDate") or el.findtext("ReleaseYear") or "")[:4],
                    "pub": el.findtext("Publisher") or "", "dev": el.findtext("Developer") or ""}
            el.clear()
        elif el.tag == "GameAlternateName":
            alts.setdefault(el.findtext("DatabaseID"), []).append([el.findtext("AlternateName"), el.findtext("Region") or ""])
            el.clear()
        elif el.tag == "GameImage":
            t = el.findtext("Type")
            if t in TYPES:
                imgs.setdefault(el.findtext("DatabaseID"), []).append([t, el.findtext("Region") or "", el.findtext("FileName")])
            el.clear()
    for gid, g in games.items():
        if gid in alts:
            g["alt"] = alts[gid]
    json.dump({"games": games, "img": {k: v for k, v in imgs.items() if k in games}}, open(out, "w"))
    print(len(games), "games,", sum(len(v) for k, v in imgs.items() if k in games), "pictures")


if __name__ == "__main__":
    main()
