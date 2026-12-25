"""Read Firefox and Chrome profiles without modifying them."""
import base64
import configparser
import os
import json
from pathlib import Path
import sqlite3
import sys


def rows(database, query):
    with sqlite3.connect(database.resolve().as_uri() + "?mode=ro", uri=True) as db:
        return db.execute(query).fetchall()


def chrome_bookmarks(node):
    if node.get("type") == "url":
        yield node["url"], node.get("name", "")
    for child in node.get("children", []):
        yield from chrome_bookmarks(child)


def emit(kind, entries):
    for url, name in entries:
        if url and "\0" not in url and "\0" not in (name or ""):
            fields = (base64.b64encode(value.encode()).decode()
                      for value in (url, name or ""))
            print(kind, *fields, sep="\t")


def profiles(browser):
    home = Path.home()
    config = Path(os.environ.get("XDG_CONFIG_HOME") or home / ".config")
    candidates = []
    if browser == "firefox":
        roots = [home / ".mozilla/firefox", config / "mozilla/firefox",
                 home / "snap/firefox/common/.mozilla/firefox",
                 home / ".var/app/org.mozilla.firefox/.mozilla/firefox"]
        for root in roots:
            ini = configparser.ConfigParser(interpolation=None)
            try:
                ini.read(root / "profiles.ini", encoding="utf-8")
            except (OSError, configparser.Error):
                pass
            defaults = {ini[section].get("Default") for section in ini.sections()
                        if section.startswith("Install")}
            for section in ini.sections():
                entry = ini[section]
                if not section.startswith("Profile") or not entry.get("Path"):
                    continue
                path = Path(entry["Path"])
                if entry.get("IsRelative", "1") == "1":
                    path = root / path
                priority = 0 if entry["Path"] in defaults else 1 if entry.get("Default") == "1" else 2
                candidates.append((priority, path, entry.get("Name") or path.name))
            candidates.extend((3, db.parent, db.parent.name) for db in root.glob("*/places.sqlite"))
        valid = lambda path: (path / "places.sqlite").is_file()
    else:
        roots = [config / "google-chrome",
                 home / ".var/app/com.google.Chrome/config/google-chrome"]
        for root in roots:
            try:
                state = json.loads((root / "Local State").read_text(encoding="utf-8"))["profile"]
            except (OSError, ValueError, KeyError):
                state = {}
            names = state.get("info_cache", {})
            last_used = state.get("last_used")
            for path in sorted(root.glob("*")):
                if path.is_dir():
                    label = names.get(path.name, {}).get("name") or path.name
                    priority = 0 if path.name == last_used else 1 if path.name == "Default" else 2
                    candidates.append((priority, path, label))
        valid = lambda path: (path / "History").is_file() or (path / "Bookmarks").is_file()
    seen = set()
    for _, path, label in sorted(candidates, key=lambda item: item[0]):
        resolved = path.resolve()
        if resolved not in seen and valid(path):
            seen.add(resolved)
            yield str(path), label


def main():
    browser, directory = sys.argv[1:]
    if directory == "--profiles":
        emit("P", profiles(browser))
        return
    profile = Path(directory)
    if browser == "firefox":
        database = profile / "places.sqlite"
        bookmarks = rows(database, """
            SELECT p.url, b.title FROM moz_bookmarks b JOIN moz_places p ON b.fk = p.id
            WHERE b.type = 1 AND p.url NOT LIKE 'place:%'
            ORDER BY b.parent, b.position
        """)
        history = rows(database, """
            SELECT url, title FROM moz_places WHERE last_visit_date IS NOT NULL
            ORDER BY last_visit_date DESC
        """)
    else:
        bookmarks_path = profile / "Bookmarks"
        history_path = profile / "History"
        if not bookmarks_path.is_file() and not history_path.is_file():
            raise ValueError("Select the Chrome profile folder containing Bookmarks or History.")
        bookmarks = []
        if bookmarks_path.is_file():
            with bookmarks_path.open(encoding="utf-8") as file:
                roots = json.load(file)["roots"]
            for root in roots.values():
                bookmarks.extend(chrome_bookmarks(root))
        history = rows(history_path, """
            SELECT url, title FROM urls WHERE visit_count > 0 ORDER BY last_visit_time DESC
        """) if history_path.is_file() else []
    emit("B", bookmarks)
    emit("H", history)


if __name__ == "__main__":
    try:
        main()
    except (OSError, sqlite3.Error, ValueError, KeyError) as error:
        sys.exit(str(error))
