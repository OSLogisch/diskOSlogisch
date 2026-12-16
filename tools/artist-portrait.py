#!/usr/bin/env python3
"""Opt-in Wikimedia portrait import for diskOS. Run on a computer with SD access.
No guessing artist identities; the user explicitly selects a Commons file.
"""
import argparse
import html
import json
from pathlib import Path
import re
import urllib.parse
import urllib.request

API = "https://commons.wikimedia.org/w/api.php"
UA = "diskOSlogisch-artist-portrait/1.0 (https://github.com/OSLogisch/diskOSlogisch)"
MAX = 2 * 1024 * 1024


def safe_url(url, host):
    u = urllib.parse.urlsplit(url)
    return u.scheme == "https" and u.netloc == host and not u.fragment


class SafeRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        host = urllib.parse.urlsplit(req.full_url).netloc
        if not safe_url(newurl, host):
            raise ValueError("Unexpected download redirect")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def get(url, host, limit):
    if not safe_url(url, host):
        raise ValueError("Unexpected URL")
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.build_opener(SafeRedirect()).open(req, timeout=15) as r:
        data = r.read(limit + 1)
    if len(data) > limit:
        raise ValueError("Response too large")
    return data


def query(**params):
    data = get(API + "?" + urllib.parse.urlencode({"action": "query", "format": "json", "formatversion": 2, **params}),
               "commons.wikimedia.org", MAX)
    value = json.loads(data)
    if "error" in value:
        raise ValueError(str(value["error"].get("info", "Commons API error")))
    return value["query"]


def find(name):
    return query(list="search", srnamespace=6, srlimit=12, srsearch=name)["search"]


def plain(s):
    return html.unescape(re.sub(r"<[^>]*>", "", s)).strip()


def choose(title):
    if not title.startswith("File:") or len(title) > 500:
        raise ValueError("Specify an exact Commons File: title")
    pages = query(titles=title, prop="imageinfo", iiprop="url|mime|extmetadata", iiurlwidth=512)["pages"]
    if len(pages) != 1 or not pages[0].get("imageinfo"):
        raise ValueError("File not found")
    p = pages[0]
    info = p["imageinfo"][0]
    meta = info.get("extmetadata", {})
    def field(name):
        return plain(meta.get(name, {}).get("value", ""))
    author, license_name, license_url = field("Artist"), field("LicenseShortName"), field("LicenseUrl")
    source = info.get("descriptionurl", "")
    if not author or not license_name or not safe_url(source, "commons.wikimedia.org"):
        raise ValueError("Missing author, license or source")
    return info.get("thumburl", ""), {"file": p["title"], "source": source, "author": author,
                                      "license": license_name, "license_url": license_url}


def filename(name):
    if not name or name in (".", "..") or name[-1] in ". " or len(name.encode("utf8")) > 180 or any(ord(c) < 32 or c in '/\\:*?"<>|' for c in name):
        raise ValueError("Artist name cannot be used as a portable SD filename")
    if name.split(".")[0].upper() in {"CON","PRN","AUX","NUL",*(f"COM{i}" for i in range(1,10)),*(f"LPT{i}" for i in range(1,10))}:
        raise ValueError("Reserved filename")
    return name


def install(root, name, data, credit):
    name = filename(name)
    root = Path(root).resolve(strict=True)
    if not root.is_dir():
        raise ValueError("SD root must be a directory")
    if len(data) > MAX or len(data) < 64:
        raise ValueError("Invalid image size")
    ext = ".jpg" if data.startswith(b"\xff\xd8\xff") else ".png" if data.startswith(b"\x89PNG\r\n\x1a\n") else None
    if not ext:
        raise ValueError("Thumbnail is not JPEG or PNG")
    folder = root / ".diskos" / "artists"
    for part in (root / ".diskos", folder):
        if part.is_symlink():
            raise ValueError("Refusing symlink directory")
        part.mkdir(exist_ok=True)
    # Never overwrite a local portrait or its attribution.
    for suffix in (".jpg", ".jpeg", ".png", ".bmp", ".credit.json", ".credit.txt"):
        p = folder / (name + suffix)
        if p.exists() or p.is_symlink():
            raise FileExistsError(str(p))
    dest, note = folder / (name + ext), folder / (name + ".credit.json")
    with note.open("x", encoding="utf8") as f:
        json.dump(credit, f, ensure_ascii=False, indent=2)
    created = False
    try:
        with dest.open("xb") as f:
            created = True
            f.write(data)
    except Exception:
        if created:
            dest.unlink(missing_ok=True)
        note.unlink(missing_ok=True)
        raise
    return dest


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("artist")
    p.add_argument("--file", help="Exact Commons File: title, selected by you")
    p.add_argument("--sd", type=Path, help="Mounted SD card root")
    p.add_argument("--accept", action="store_true", help="Confirm identity and license after reviewing displayed attribution")
    a = p.parse_args()
    if not a.file:
        for result in find(a.artist):
            print(result["title"])
        return
    url, credit = choose(a.file)
    print(json.dumps(credit, ensure_ascii=False, indent=2))
    if not a.accept:
        print("Check identity and license. Repeat with --accept and --sd to import.")
        return
    if not a.sd:
        p.error("--sd is required with --accept")
    data = get(url, "upload.wikimedia.org", MAX)
    print(install(a.sd, a.artist, data, credit))


if __name__ == "__main__":
    main()
