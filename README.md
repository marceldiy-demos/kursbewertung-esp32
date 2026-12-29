# Kursbewertung ESP32

Feedbackbogen auf Papier? Dieses kleine Display macht sein eigenes WLAN. Handy scannen, am Handy bewerten, fertig. Die Antworten bleiben auf dem Gerät, als CSV zum Herunterladen.

<p align="center">
  <img src="bilder/geraet_qr.jpg" width="260" alt="Das Gerät im Stand: Display zeigt „WLAN verbinden“ mit großem QR-Code, links „Seite kommt von selbst“, rechts „Antworten 1“.">
  <img src="bilder/danke.jpg" width="260" alt="Nach jeder Abgabe: Feuerwerk auf dem Display, zum Schluss „DANKE!“.">
  <img src="bilder/auswertung.jpg" width="260" alt="Auswertung am Gerät: Anzahl der Antworten, grüner Smiley, Balken je Sternefrage und Tempo-Verteilung.">
</p>
<p align="center"><sub>3D-Nachbau mit Beispieldaten, das Display zeigt die echte Oberfläche.</sub></p>

<p align="center">
  <img src="bilder/foto_platine.jpg" width="390" alt="Foto des echten Geräts: gelbe Platine ESP32-2432S028 von hinten im Acryl-Sandwich mit vier Schrauben.">
  <img src="bilder/feuerwerk.gif" width="390" alt="Animation: Raketen und Explosionen auf dem Display, am Ende „DANKE!“.">
</p>

<p align="center"><b>Kein Internet. Kein Konto. Keine Namen, keine Uhrzeit gespeichert.</b></p>

## Kennst du das?

Am Ende des Kurses gehen Zettel rum. Die Hälfte bleibt leer, der Rest muss abgetippt werden, und an der Handschrift erkennt man trotzdem, wer was geschrieben hat.

Hier steht stattdessen ein Display auf dem Tisch. Wer bewerten will, scannt den QR-Code, das Handy verbindet sich mit dem WLAN des Geräts und die Bewertungsseite geht von selbst auf. Sterne tippen, absenden, auf dem Display gibt es ein Feuerwerk. Die Auswertung siehst du sofort am Gerät, die Rohdaten holst du als CSV.

Das geht genauso für Kundenfeedback am Tresen, nach einem Workshop oder am Messestand. Die Fragen stehen in einer Datei.

## Was es kann

- **Eigenes WLAN mit Anmeldeseite (Captive Portal):** Nach dem Verbinden öffnet Android die Bewertungsseite von selbst. Klappt das nicht (z. B. iPhone), gibt es am Display einen zweiten QR-Code direkt zur Seite. Ohne QR: `http://4.3.2.1/` im Browser.
- **Fragen aus einer Datei:** Sterne (1–5), Auswahl und Freitext. Nur die erste Frage (Gesamteindruck) ist Pflicht.
- **Feuerwerk** bei jeder Abgabe, immer gleich, egal wie die Bewertung ausfällt.
- **Auswertung am Display:** Anzahl, Smiley nach Gesamteindruck, Balken je Sternefrage, Verteilung der Auswahlfrage.
- **Admin-Seite mit PIN:** CSV herunterladen, als Text anzeigen, alle Antworten löschen (nur mit zusätzlichem Druck auf den BOOT-Knopf am Gerät).
- **Datensparsam:** keine Namen, keine Zeitstempel, keine IP- oder MAC-Adressen in den Daten. Der CSV-Export mischt die Zeilen bei jedem Download neu. Nach der Abgabe wird das Handy nach 8 s aus dem WLAN geworfen und 10 min nicht wieder hereingelassen (die Sperre liegt nur im Arbeitsspeicher).

## Was es nicht kann

Ehrlich gesagt:

- **Höchstens 8 Handys gleichzeitig** im WLAN. Der Rauswurf nach der Abgabe macht Plätze schnell wieder frei. Wer sich nur verbindet und nicht abstimmt, belegt einen Platz bis zu 5 min.
- **Praxistest steht noch aus.** Getestet ist es am Schreibtisch mit wenigen Handys, nicht mit einer vollen Gruppe.
- **Anonym heißt hier: ohne Namen und Uhrzeit, nicht unbeobachtbar.** Gibt jemand allein ab, während du danebenstehst, verraten Zähler und Feuerwerk, dass gerade diese Person abgestimmt hat. Bei sehr kleinen Gruppen lassen sich Freitexte oft zuordnen.
- **Doppelte Abgaben** werden nur per Hinweis im Browser erkannt, es gibt keine harte Sperre.
- **Offenes WLAN** in der Standard-Einstellung: Wer in Reichweite ist, kann abstimmen, und PIN und CSV laufen unverschlüsselt (HTTP). Für WPA2 trägst du ein Passwort ein, siehe [Einstellungen](#einstellungen).
- **Keine Uhr** auf dem Board. Das ist Absicht.
- Der Webserver arbeitet eine Anfrage nach der anderen ab. Ein langsames Handy kann die anderen kurz bremsen.

## Teile

| Teil | Hinweis |
|---|---|
| ESP32-2432S028 („Cheap Yellow Display“, CYD) | 2,8"-Display 320×240 mit Touch, ESP32 drauf. Es gibt Varianten mit Micro-USB und mit USB-C. |
| Powerbank | Jede, die einfache USB-Verbraucher nicht abschaltet. Das Gerät braucht wenig Strom. |
| USB-Kabel | passend zum Board, kurz |
| Acryl-Sandwich (optional) | zwei Acrylplatten mit vier Schrauben und Abstandshaltern, wird oft passend zum CYD verkauft |

Löten musst du nichts.

## Flashen

Du brauchst [PlatformIO](https://platformio.org/) (als Erweiterung in VS Code oder als Kommandozeile `pio`). Bibliotheken holt PlatformIO beim ersten Build selbst (TFT_eSPI). Die Python-Hilfe `werkzeug/erzeugen.py` nutzt nur die Standardbibliothek.

```sh
git clone https://github.com/marceldiy-demos/kursbewertung-esp32.git
cd kursbewertung-esp32

# 1. Eigene Einstellungen anlegen und mindestens die PIN ändern
cp src/konfig.beispiel.h src/konfig.h

# 2. Bauen und flashen (Port ggf. anpassen, unter Windows z. B. COM3)
pio run -t upload --upload-port /dev/ttyUSB0

# 3. Optional: Log mitlesen
pio device monitor -b 115200
```

`src/konfig.h` steht in `.gitignore`. Deine PIN landet also nicht versehentlich in einem Commit. Fehlt die Datei, bricht der Build mit einem Hinweis ab.

Vor jedem Build erzeugt `werkzeug/erzeugen.py` aus den Fragen die Datei `src/generiert.h` und eine Vorschau `output/bewertung.html`, die du im Browser öffnen kannst.

**Host-Test ohne Gerät** (CSV, Prüfung, Statistik, DNS):

```sh
python3 werkzeug/erzeugen.py
g++ -std=c++17 -Wall -Isrc test/test_kern.cpp src/kern.cpp -o test_kern && ./test_kern
```

### Einstellungen

Alles in `src/konfig.h`:

| Wert | Bedeutung |
|---|---|
| `ADMIN_PIN` | PIN für die Admin-Seite. Bitte nur Ziffern, die Vorlage enthält `"DEINE_PIN"`. |
| `WLAN_SSID` | Name des WLANs, steht auch im QR-Code |
| `WLAN_PASSWORT` | leer = offenes WLAN; mindestens 8 Zeichen = WPA2, der QR-Code enthält es dann automatisch |
| `ROTATION` | 1 oder 3 (um 180° gedreht, dann auch `TOUCH_*_SPIEGELN` auf `true`) |
| `FEUERWERK`, `FEUERWERK_BEIM_START` | Feuerwerk an/aus, einmal beim Einschalten als Sichtprobe |
| `TOUCH_X_MIN` … `TOUCH_Y_MAX` | Touch-Kalibrierung. Liegt der Druckpunkt daneben: im Log steht `[TOUCH] roh x/y -> x/y`. |
| `LOG_DIAG` | Diagnosezeilen im seriellen Log (nie im Flash, nie mit MAC) |

Die Geräteadresse `4.3.2.1` ist Absicht: Android öffnet die Anmeldeseite mit einer privaten Adresse (192.168.x.x) oft nicht.

## Fragen anpassen

Die Fragen stehen in [`web/fragen.json`](web/fragen.json). Ändern, neu flashen, fertig. Beispiel für Kundenfeedback am Tresen:

```json
{
  "titel": "Wie war's bei uns?",
  "einleitung": "Anonym, dauert eine Minute.",
  "fragen": [
    {"id": "gesamt",   "typ": "sterne",  "pflicht": true, "kurz": "Gesamt",  "text": "Wie zufrieden warst du insgesamt?"},
    {"id": "beratung", "typ": "sterne",  "kurz": "Beratung", "text": "Wie war die Beratung?"},
    {"id": "warten",   "typ": "auswahl", "kurz": "Warten",   "text": "Wie lange hast du gewartet?", "optionen": ["kaum", "okay", "zu lange"]},
    {"id": "wunsch",   "typ": "text",    "max": 300, "kurz": "Wunsch", "text": "Was sollen wir besser machen?"}
  ]
}
```

Regeln (der Build prüft sie und meldet Fehler im Klartext):

- `typ`: `sterne` (1–5), `auswahl` (mit mindestens zwei `optionen`) oder `text` (`max` Zeichen, Standard 500)
- `id`: eindeutig, nur Buchstaben, Ziffern und `_`. `zeit` ist gesperrt (kein Zeitfeld, mit Absicht).
- `kurz`: Name auf dem Display, ASCII ohne Umlaute, höchstens 8 Zeichen
- Die **erste Frage muss eine Sternefrage** sein, sie steuert den Smiley.

**Achtung:** Nach einer Änderung der Fragen passt die alte CSV nicht mehr. Vorher CSV holen und auf der Admin-Seite löschen.

## Bedienung

Das Display hat drei Ansichten. Umschalten per Touch auf die Knöpfe unten oder mit dem BOOT-Knopf.

- **Start:** großer WLAN-QR-Code und Zahl der Antworten. Links unten der QR-Knopf, rechts unten der Auswertungs-Knopf.
- **Seite-QR:** QR-Code direkt zur Bewertungsseite, für Handys, bei denen sich die Anmeldeseite nicht von selbst öffnet. Erst mit dem WLAN verbinden, dann scannen.
- **Auswertung:** Ergebnisse am Gerät. Nur in dieser Ansicht ist die Admin-Seite erreichbar.

Ablauf beim Bewerten: QR scannen → mit dem WLAN verbinden → Seite öffnet sich → bewerten → absenden → Feuerwerk. Nach 8 s trennt das Gerät das Handy.

## CSV-Export

1. Am Gerät auf **Auswertung** schalten. Dann ist der Rauswurf pausiert und auch ein Handy, das schon abgestimmt hat, kommt wieder ins WLAN.
2. Mit dem WLAN verbinden. Die Anmeldeseite fragt jetzt nach der PIN (sonst `http://4.3.2.1/admin` im Browser).
3. **CSV herunterladen.** Im Anmeldefenster von Android sind Downloads oft gesperrt. Dann **CSV als Text anzeigen**, alles markieren und kopieren. Wo der Browser es kann, gibt es auch **CSV teilen**.

Die Datei `kursbewertung.csv` ist mit Semikolon getrennt und UTF-8 mit BOM, sie öffnet sich direkt in Excel. Spalten: `Nr` und je Frage eine Spalte, ohne Zeitstempel und ohne Adressen. Die Zeilen werden bei jedem Download gemischt und neu nummeriert. Freitexte, die mit `= + - @` beginnen, bekommen ein `'` davor (Schutz vor Excel-Formeln).

**Alle Antworten löschen:** auf der Admin-Seite Haken setzen und bestätigen, dann innerhalb von 15 s den BOOT-Knopf am Gerät drücken. Ohne Knopfdruck passiert nichts.

Weitere Grenzen: höchstens 5 PIN-Fehlversuche, dann 60 s Sperre. Der Speicher reicht für mehrere Tausend Antworten.

## Wofür es gedacht ist

Ein Bastelprojekt, um Rückmeldungen einzusammeln, ohne Papier und ohne Cloud. Es ist kein geprüftes Produkt, keine Umfrage-Software für Prüfungen oder Personalentscheidungen und keine Garantie für Anonymität. Wenn du es einsetzt, sag den Leuten, was gespeichert wird (siehe oben), und lösch die Daten, wenn du sie nicht mehr brauchst.

Bereitgestellt ohne Gewähr, siehe [Lizenz](LICENSE).

## Lizenz

MIT, siehe [LICENSE](LICENSE). Verwendete Bibliothek: [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) (eigene Lizenz). Der QR-Code-Generator stammt aus dem ESP32-Arduino-Core.

## English summary

A small offline feedback device built on the ESP32-2432S028 ("Cheap Yellow Display"). It opens its own Wi-Fi network with a captive portal: scan the QR code, the rating page opens on the phone, tap stars, submit, and the display shows fireworks. Results are shown on the device and can be downloaded as CSV via a PIN-protected admin page. No internet, no account, no names, no timestamps, no IP or MAC addresses are stored; the CSV export is shuffled on every download. Limits: at most 8 phones at once, not yet tested with a full group, and with single submissions the counter reveals who just voted. Questions live in `web/fragen.json`. Build with PlatformIO after copying `src/konfig.beispiel.h` to `src/konfig.h` and setting your own PIN. The user interface is in German. Hobby project, provided as is, MIT license.
