// Host-Test für src/kern.cpp (ohne Arduino). Aufruf siehe README.md:
//   g++ -std=c++17 -Wall -Isrc test/test_kern.cpp src/kern.cpp -o $TMPDIR/test_kern && $TMPDIR/test_kern
#define PROGMEM  // generiert.h nutzt PROGMEM (nur auf dem ESP32 relevant)
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "generiert.h"
#include "kern.h"
#include "konfig.h"

static int fehler = 0, tests = 0;
#define PRUEFE(bed)                                                   \
  do {                                                                \
    tests++;                                                          \
    if (!(bed)) { fehler++; printf("FEHLER Zeile %d: %s\n", __LINE__, #bed); } \
  } while (0)

static std::vector<std::vector<std::string>> zerlegen(const std::string &csv) {
  std::vector<std::vector<std::string>> r;
  CsvLeser l;
  for (char c : csv)
    if (l.zeichen(c)) r.push_back(l.felder());
  if (l.ende()) r.push_back(l.felder());
  return r;
}

int main() {
  // ---- csvFeld ----
  PRUEFE(csvFeld("") == "");
  PRUEFE(csvFeld("hallo") == "hallo");
  PRUEFE(csvFeld("a;b") == "\"a;b\"");
  PRUEFE(csvFeld("er sagte \"gut\"") == "\"er sagte \"\"gut\"\"\"");
  PRUEFE(csvFeld("zeile1\nzeile2") == "\"zeile1\nzeile2\"");
  PRUEFE(csvFeld("=SUMME(A1)") == "'=SUMME(A1)");
  PRUEFE(csvFeld("- Punkt") == "'- Punkt");
  PRUEFE(ohneFormelschutz(csvFeld("=SUMME(A1)")) == "=SUMME(A1)" && ohneFormelschutz("'- Punkt") == "- Punkt");
  PRUEFE(ohneFormelschutz("'ok") == "'ok" && ohneFormelschutz("") == "" && ohneFormelschutz("'") == "'");
  PRUEFE(csvFeld("Größe ä ö ü ß") == "Größe ä ö ü ß");

  // ---- Kopf + Zeile + Rücklesen (Rundreise) ----
  std::string kopf = csvKopf(FRAGEN, ANZAHL_FRAGEN);
  PRUEFE(kopf.rfind("\xEF\xBB\xBFNr;", 0) == 0);
  PRUEFE(kopf.size() >= 2 && kopf.substr(kopf.size() - 2) == "\r\n");
  std::vector<std::string> w(ANZAHL_FRAGEN);
  w[0] = "5";
  w[5] = "passend";
  w[6] = "Alles; \"super\"\r\nzweite Zeile";
  w[7] = "=1+1";
  std::string fehlertext;
  PRUEFE(antwortPruefen(FRAGEN, ANZAHL_FRAGEN, w, fehlertext));
  PRUEFE(w[6] == "Alles; \"super\"\nzweite Zeile");  // \r\n normalisiert
  std::string csv = kopf + csvZeile(1, w);
  std::vector<std::string> w2(ANZAHL_FRAGEN);
  w2[0] = "2"; w2[1] = "3";
  PRUEFE(antwortPruefen(FRAGEN, ANZAHL_FRAGEN, w2, fehlertext));
  csv += csvZeile(2, w2);
  auto zeilen = zerlegen(csv);
  PRUEFE(zeilen.size() == 3);
  PRUEFE((int)zeilen[0].size() == ANZAHL_FRAGEN + 1);
  PRUEFE(zeilen[0][1] == FRAGEN[0].text);
  PRUEFE(zeilen[1][0] == "1");
  PRUEFE(zeilen[1][7] == w[6]);       // Freitext mit ; " und Umbruch kommt unverändert zurück
  PRUEFE(zeilen[1][8] == "'=1+1");    // Formel entschärft
  PRUEFE(zeilen[2][0] == "2" && zeilen[2][1] == "2" && zeilen[2][2] == "3");
  PRUEFE(zerlegen("a;b").size() == 1);  // letzte Zeile ohne Umbruch
  PRUEFE(zerlegen("a;\"\"\r\n\r\n").size() == 1 && zerlegen("a;\"\"\r\n")[0][1] == "");

  // ---- Prüfung ----
  std::vector<std::string> p(ANZAHL_FRAGEN);
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));  // Gesamteindruck ist Pflicht
  p[0] = "6";
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[0] = "0";
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[0] = "45";
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[0] = "4";
  PRUEFE(antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[5] = "viel zu schnell";
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[5] = "zu schnell";
  std::string lang;
  for (int i = 0; i < 500; i++) lang += "ä";  // 500 Zeichen, 1000 Bytes -> erlaubt
  p[6] = lang;
  PRUEFE(antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[6] = lang + "x";
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[6] = "  \x01text\x7f  ";
  PRUEFE(antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext) && p[6] == "text");
  std::vector<std::string> kurz(3);
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, kurz, fehlertext));
  PRUEFE(utf8Laenge("aäß€😀") == 5);
  p[6] = std::string(100000, '\x80');  // ungültiges UTF-8: Codepunkt-Länge 0, aber 100 000 Bytes
  PRUEFE(!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));
  p[6] = "";
  for (int i = 0; i < 500; i++) p[6] += "😀";  // 500 Zeichen à 4 Bytes = genau die Grenze
  PRUEFE(antwortPruefen(FRAGEN, ANZAHL_FRAGEN, p, fehlertext));

  // ---- Statistik ----
  Statistik st;
  st.init(FRAGEN, ANZAHL_FRAGEN);
  PRUEFE(mittel(st, 0) < 0);
  for (size_t i = 1; i < zeilen.size(); i++) statistikAufnehmen(st, FRAGEN, ANZAHL_FRAGEN, zeilen[i]);
  statistikAufnehmen(st, FRAGEN, ANZAHL_FRAGEN, {"9", "1"});  // kaputte Zeile -> ignoriert
  PRUEFE(st.anzahl == 2);
  PRUEFE(mittel(st, 0) > 3.49 && mittel(st, 0) < 3.51);  // (5+2)/2
  PRUEFE(mittel(st, 1) == 3.0);
  PRUEFE(mittel(st, 2) < 0);
  PRUEFE(st.optionZaehler[5][1] == 1 && st.optionZaehler[5][0] == 0);
  PRUEFE(zahlDeutsch(3.5) == "3,5" && zahlDeutsch(4.25, 2) == "4,25" && zahlDeutsch(4.96) == "5,0");
  PRUEFE(smileyStufe(-1) == 0 && smileyStufe(2.99) == 1 && smileyStufe(3.0) == 2 && smileyStufe(3.99) == 2 && smileyStufe(4.0) == 3);

  // ---- Sonstiges ----
  PRUEFE(htmlEscape("<b>\"x\" & 'y'</b>") == "&lt;b&gt;&quot;x&quot; &amp; &#39;y&#39;&lt;/b&gt;");
  PRUEFE(wlanQrText("Kursbewertung", "beispiel123") == "WIFI:T:WPA;S:Kursbewertung;P:beispiel123;;");
  PRUEFE(wlanQrText("a;b", "p:w") == "WIFI:T:WPA;S:a\\;b;P:p\\:w;;");
  // offenes WLAN (Standard der Vorlage): genau dieser Text steht im ersten QR-Code
  PRUEFE(wlanQrText("Kursbewertung", "") == "WIFI:T:nopass;S:Kursbewertung;;");
  PRUEFE(wlanQrText("a;b", "") == "WIFI:T:nopass;S:a\\;b;;");

  // ---- Captive-Portal-DNS ----
  {
    const uint8_t *ip = AP_IP_BYTES;  // 4.3.2.1 aus konfig.h
    // AP-Adresse darf nicht privat sein (RFC 1918), sonst öffnet Android das Portal nicht (an einem Android-Handy beobachtet)
    PRUEFE(ip[0] == 4 && ip[1] == 3 && ip[2] == 2 && ip[3] == 1);
    PRUEFE(ip[0] != 10 && !(ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) && !(ip[0] == 192 && ip[1] == 168));
    PRUEFE(ip[3] < 2 || ip[3] > 101);  // nicht im DHCP-Bereich .2–.101
    uint8_t a[512];
    // Anfrage "connectivitycheck.gstatic.com" Typ A, wie Android sie mit EDNS (OPT, ARCOUNT=1) schickt
    std::vector<uint8_t> q = {0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 1};
    for (const char *l : {"connectivitycheck", "gstatic", "com"}) {
      q.push_back((uint8_t)strlen(l));
      q.insert(q.end(), l, l + strlen(l));
    }
    q.insert(q.end(), {0, 0, 1, 0, 1});                                 // Ende Name, QTYPE A, QCLASS IN
    size_t frage = q.size();
    q.insert(q.end(), {0, 0, 41, 0x05, 0xC0, 0, 0, 0, 0, 0, 0});        // OPT-Eintrag (EDNS0)
    size_t n = dnsAntwort(q.data(), q.size(), a, sizeof a, ip);
    PRUEFE(n == frage + 16);
    PRUEFE(a[0] == 0x12 && a[1] == 0x34 && (a[2] & 0x80) && (a[2] & 0x01) && (a[3] & 0x0F) == 0);
    PRUEFE(a[5] == 1 && a[7] == 1 && a[9] == 0 && a[11] == 0);           // 1 Frage, 1 Antwort, kein OPT zurück
    PRUEFE(memcmp(a + 12, q.data() + 12, frage - 12) == 0);              // Frage unverändert
    PRUEFE(a[frage] == 0xC0 && a[frage + 1] == 0x0C && a[frage + 3] == 1 && a[frage + 11] == 4);
    PRUEFE(memcmp(a + frage + 12, ip, 4) == 0);
    // ohne EDNS (iPhone/Windows) genauso
    std::vector<uint8_t> ohne(q.begin(), q.begin() + frage);
    ohne[11] = 0;
    PRUEFE(dnsAntwort(ohne.data(), ohne.size(), a, sizeof a, ip) == frage + 16 && a[7] == 1);
    // AAAA (28) und HTTPS (65): leere Antwort, kein falscher A-Eintrag
    ohne[frage - 3] = 28;
    PRUEFE(dnsAntwort(ohne.data(), ohne.size(), a, sizeof a, ip) == frage && a[7] == 0 && (a[3] & 0x0F) == 0);
    ohne[frage - 3] = 65;
    PRUEFE(dnsAntwort(ohne.data(), ohne.size(), a, sizeof a, ip) == frage && a[7] == 0);
    // Müll: zu kurz, abgeschnittene Frage, Antwortpaket, zwei Fragen, zu kleiner Puffer
    PRUEFE(dnsAntwort(ohne.data(), 11, a, sizeof a, ip) == 0);
    PRUEFE(dnsAntwort(ohne.data(), frage - 2, a, sizeof a, ip) == 0);
    ohne[2] |= 0x80;
    PRUEFE(dnsAntwort(ohne.data(), ohne.size(), a, sizeof a, ip) == 0);
    ohne[2] &= 0x7F;
    ohne[5] = 2;
    PRUEFE(dnsAntwort(ohne.data(), ohne.size(), a, sizeof a, ip) == 0);
    PRUEFE(dnsAntwort(q.data(), q.size(), a, frage + 15, ip) == 0);
    // Diagnose: Name + Typ lesen
    std::string name;
    uint16_t typ = 0;
    PRUEFE(dnsFrageLesen(q.data(), q.size(), name, typ) && name == "connectivitycheck.gstatic.com" && typ == 1);
    ohne[frage - 3] = 65;
    PRUEFE(dnsFrageLesen(ohne.data(), ohne.size(), name, typ) && typ == 65 && dnsTypName(typ) == "HTTPS");
    PRUEFE(!dnsFrageLesen(ohne.data(), 11, name, typ) && !dnsFrageLesen(ohne.data(), frage - 4, name, typ));
    PRUEFE(!dnsFrageLesen(ohne.data(), 20, name, typ));  // Label länger als die Anfrage
    PRUEFE(dnsTypName(28) == "AAAA" && dnsTypName(99) == "TYP99");
  }

  printf("%d Tests, %d Fehler\n", tests, fehler);
  return fehler ? 1 : 0;
}
