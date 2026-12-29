"""Erzeugt aus web/fragen.json und web/index.html:
  - src/generiert.h          (Fragen-Tabelle + fertige HTML-Seite für die Firmware)
  - output/bewertung.html    (dieselbe Seite zum lokalen Öffnen im Browser)

Läuft automatisch vor jedem PlatformIO-Build (extra_scripts in platformio.ini),
geht aber auch einzeln:  python3 werkzeug/erzeugen.py
Nur Standardbibliothek.
"""
import json
import sys
from pathlib import Path

try:
    Import("env")  # noqa: F821 – nur innerhalb von PlatformIO/SCons vorhanden
    PROJEKT = Path(env.subst("$PROJECT_DIR"))  # noqa: F821
except NameError:
    PROJEKT = Path(__file__).resolve().parent.parent

MARKE = "/*FRAGEN*/null/*ENDE*/"
TYPEN = {"sterne": "Typ::STERNE", "auswahl": "Typ::AUSWAHL", "text": "Typ::TEXT"}


def fehler(text):
    print(f"[erzeugen.py] FEHLER in web/fragen.json: {text}")
    sys.exit(1)


def c_text(s):
    """Python-String -> C++-Stringliteral (UTF-8 bleibt erhalten)."""
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def pruefen(daten):
    fragen = daten.get("fragen")
    if not isinstance(fragen, list) or not fragen:
        fehler("'fragen' fehlt oder ist leer")
    ids = set()
    for f in fragen:
        for feld in ("id", "typ", "text", "kurz"):
            if not isinstance(f.get(feld), str) or not f[feld]:
                fehler(f"Feld '{feld}' fehlt bei {f}")
        if f["typ"] not in TYPEN:
            fehler(f"unbekannter typ '{f['typ']}' (erlaubt: sterne, auswahl, text)")
        if not f["id"].isidentifier() or f["id"] in ids or f["id"] == "zeit":
            fehler(f"id '{f['id']}' ungültig oder doppelt (nur a-z, 0-9, _)")
        ids.add(f["id"])
        if not f["kurz"].isascii() or len(f["kurz"]) > 8:
            fehler(f"kurz '{f['kurz']}' muss ASCII sein (keine Umlaute) und max. 8 Zeichen")
        if f["typ"] == "auswahl" and (not isinstance(f.get("optionen"), list) or len(f["optionen"]) < 2):
            fehler(f"Frage '{f['id']}' braucht mindestens 2 optionen")
        if f["typ"] == "text":
            f.setdefault("max", 500)
    if fragen[0]["typ"] != "sterne":
        fehler("die erste Frage muss eine Sternefrage sein (Gesamteindruck, für den Smiley)")


def header_bauen(daten, html):
    z = ["// AUTOMATISCH ERZEUGT von werkzeug/erzeugen.py – nicht von Hand ändern!",
         "// Quelle: web/fragen.json und web/index.html",
         "#pragma once",
         '#include "kern.h"',
         ""]
    for f in daten["fragen"]:
        if f["typ"] == "auswahl":
            werte = ", ".join(c_text(o) for o in f["optionen"])
            z.append(f"static const char *const OPT_{f['id']}[] = {{{werte}}};")
    z.append("")
    z.append("static const Frage FRAGEN[] = {")
    for f in daten["fragen"]:
        if f["typ"] == "auswahl":
            opt, n = f"OPT_{f['id']}", len(f["optionen"])
        else:
            opt, n = "nullptr", 0
        z.append(f"  {{{c_text(f['id'])}, {c_text(f['text'])}, {c_text(f['kurz'])}, {TYPEN[f['typ']]}, "
                 f"{'true' if f.get('pflicht') else 'false'}, {opt}, {n}, {int(f.get('max', 0))}}},")
    z.append("};")
    z.append("static const int ANZAHL_FRAGEN = sizeof(FRAGEN) / sizeof(FRAGEN[0]);")
    z.append("static const int INDEX_GESAMT = 0;  // erste Frage = Gesamteindruck (Smiley)")
    z.append("")
    if ")HTML\"" in html:
        fehler("index.html enthält die Zeichenfolge )HTML\" – bitte umformulieren")
    z.append('static const char SEITE_HTML[] PROGMEM = R"HTML(' + html + ')HTML";')
    return "\n".join(z) + "\n"


def schreiben_falls_neu(pfad, inhalt):
    pfad.parent.mkdir(parents=True, exist_ok=True)
    if pfad.exists() and pfad.read_text(encoding="utf-8") == inhalt:
        return
    pfad.write_text(inhalt, encoding="utf-8")
    print(f"[erzeugen.py] geschrieben: {pfad.relative_to(PROJEKT)}")


def main():
    # Eigene Einstellungen fehlen? Klare Meldung statt Compilerfehler „konfig.h not found“
    if not (PROJEKT / "src/konfig.h").exists():
        print("[erzeugen.py] FEHLER: src/konfig.h fehlt. Vorlage kopieren und anpassen:\n"
              "  cp src/konfig.beispiel.h src/konfig.h")
        sys.exit(1)
    try:
        daten = json.loads((PROJEKT / "web/fragen.json").read_text(encoding="utf-8"))
    except json.JSONDecodeError as e:
        fehler(f"kein gültiges JSON: {e}")
    pruefen(daten)
    vorlage = (PROJEKT / "web/index.html").read_text(encoding="utf-8")
    if MARKE not in vorlage:
        fehler(f"Marke {MARKE} fehlt in web/index.html")
    js = json.dumps(daten, ensure_ascii=False).replace("</", "<\\/")
    html = vorlage.replace(MARKE, js)
    schreiben_falls_neu(PROJEKT / "src/generiert.h", header_bauen(daten, html))
    schreiben_falls_neu(PROJEKT / "output/bewertung.html", html)


main()
