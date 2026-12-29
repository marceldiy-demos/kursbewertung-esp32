// Reine C++-Logik ohne Arduino-Abhängigkeit: CSV-Escaping, CSV-Lesen,
// Eingabeprüfung und Statistik. Wird auf dem ESP32 und im Host-Test
// (test/test_kern.cpp, mit g++) gleich verwendet.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

enum class Typ { STERNE, AUSWAHL, TEXT };

struct Frage {
  const char *id;               // Formularfeld-Name
  const char *text;             // Frage (Webseite + CSV-Kopfzeile)
  const char *kurz;             // Kurzname fürs Display (nur ASCII)
  Typ typ;
  bool pflicht;
  const char *const *optionen;  // nur bei AUSWAHL
  int anzahlOptionen;
  int maxLaenge;                // nur bei TEXT (Zeichen, nicht Bytes)
};

// Ein CSV-Feld für Excel (Semikolon) maskieren: Anführungszeichen verdoppeln,
// bei ; " Zeilenumbruch in Anführungszeichen setzen. Beginnt der Text mit
// = + - @ (Excel-Formel), wird ein ' vorangestellt.
std::string csvFeld(const std::string &s);

// Kopfzeile mit UTF-8-BOM: Nr;<Fragetexte>\r\n
std::string csvKopf(const Frage *fragen, int n);

// Datenzeile: Nr;<Werte>\r\n – Werte müssen vorher geprüft sein.
std::string csvZeile(int nr, const std::vector<std::string> &werte);

// Zeichenweiser CSV-Leser (für Dateien, die nicht in den RAM passen).
// zeichen() liefert true, sobald eine Zeile fertig ist; dann felder() abholen.
class CsvLeser {
 public:
  bool zeichen(char c);
  bool ende();  // Dateiende: true, falls noch eine angefangene Zeile da ist
  const std::vector<std::string> &felder() const { return fertig_; }

 private:
  std::vector<std::string> aktuell_, fertig_;
  std::string feld_;
  bool inAnf_ = false, nachAnf_ = false, zeileBegonnen_ = false;
  void feldAbschliessen();
  void zeileAbschliessen();
};

// Anzahl Zeichen (Unicode-Codepunkte) eines UTF-8-Textes
size_t utf8Laenge(const std::string &s);

// Freitext säubern: \r\n und \r -> \n, Steuerzeichen außer \n und \t entfernen,
// Leerraum vorne/hinten abschneiden.
std::string textBereinigen(const std::string &s);

// Prüft und normalisiert die Werte (eine pro Frage, gleiche Reihenfolge).
// false + Fehlertext, wenn etwas nicht passt.
bool antwortPruefen(const Frage *fragen, int n, std::vector<std::string> &werte, std::string &fehler);

struct Statistik {
  int anzahl = 0;
  std::vector<int> summe, zahl;                  // je Frage (nur STERNE genutzt)
  std::vector<std::vector<int>> optionZaehler;   // je Frage (nur AUSWAHL genutzt)
  void init(const Frage *fragen, int n);
};

// Eine CSV-Datenzeile (Nr + Werte) in die Statistik aufnehmen.
void statistikAufnehmen(Statistik &st, const Frage *fragen, int n, const std::vector<std::string> &zeile);

// Mittelwert einer Sternefrage, -1 wenn keine Antwort
double mittel(const Statistik &st, int i);

// 4.25 -> "4,3"
std::string zahlDeutsch(double wert, int nachkomma = 1);

// Smiley-Stufe nach Schnitt: 0 = keine Daten, 1 = rot (<3), 2 = gelb (>=3), 3 = grün (>=4)
int smileyStufe(double schnitt);

// HTML-Sonderzeichen maskieren (für Freitexte auf der Admin-Seite)
std::string htmlEscape(const std::string &s);

// Text für den WLAN-QR-Code: WIFI:T:WPA;S:<ssid>;P:<pw>;;  (mit Maskierung)
// Leeres Passwort = offenes WLAN: WIFI:T:nopass;S:<ssid>;;
std::string wlanQrText(const std::string &ssid, const std::string &passwort);

// Captive-Portal-DNS: baut die Antwort auf eine DNS-Anfrage. Jeder Name -> ip (Typ A);
// AAAA, HTTPS & Co. bekommen eine leere Antwort (NOERROR ohne Eintrag), damit das Handy
// IPv4 nimmt. Anfragen mit EDNS-Zusatzeintrag (OPT, ARCOUNT=1 – Android mit „Privates DNS:
// Automatisch“) werden ebenfalls beantwortet; der Zusatzeintrag wird nicht zurückgeschickt.
// Liefert die Länge der Antwort, 0 = nicht antworten (keine Anfrage, kaputt, zu groß).
size_t dnsAntwort(const uint8_t *anfrage, size_t len, uint8_t *antwort, size_t max, const uint8_t ip[4], uint32_t ttl = 60);

// Diagnose: Name und Typ der (ersten) Frage einer DNS-Anfrage lesen. false bei kaputter Anfrage.
// Nicht druckbare Zeichen im Namen werden zu '?'.
bool dnsFrageLesen(const uint8_t *anfrage, size_t len, std::string &name, uint16_t &typ);

// DNS-Typ als Text: A, AAAA, HTTPS, ANY, … sonst "TYP<n>"
std::string dnsTypName(uint16_t typ);

// Gegenstück zu csvFeld für die Anzeige: entfernt das vorangestellte ' des Formelschutzes
// ("'=x" -> "=x"). In der CSV bleibt es stehen.
std::string ohneFormelschutz(const std::string &s);
