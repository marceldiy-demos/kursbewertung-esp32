// Reine C++-Logik (siehe kern.h). Keine Arduino-Header hier einbinden!
#include "kern.h"

#include <cstdio>

std::string csvFeld(const std::string &s) {
  std::string t = s;
  // Excel würde = + - @ am Anfang als Formel deuten -> mit ' entschärfen
  if (!t.empty() && (t[0] == '=' || t[0] == '+' || t[0] == '-' || t[0] == '@')) t = "'" + t;
  bool quoten = t.find_first_of(";\"\n\r") != std::string::npos;
  if (!quoten) return t;
  std::string r = "\"";
  for (char c : t) {
    if (c == '"') r += "\"\"";
    else r += c;
  }
  r += '"';
  return r;
}

std::string csvKopf(const Frage *fragen, int n) {
  std::string r = "\xEF\xBB\xBF" "Nr";
  for (int i = 0; i < n; i++) r += ";" + csvFeld(fragen[i].text);
  return r + "\r\n";
}

std::string csvZeile(int nr, const std::vector<std::string> &werte) {
  std::string r = std::to_string(nr);
  for (const auto &w : werte) r += ";" + csvFeld(w);
  return r + "\r\n";
}

// ---- CSV-Leser ------------------------------------------------------------
void CsvLeser::feldAbschliessen() {
  aktuell_.push_back(feld_);
  feld_.clear();
  inAnf_ = nachAnf_ = false;
}

void CsvLeser::zeileAbschliessen() {
  feldAbschliessen();
  fertig_.swap(aktuell_);
  aktuell_.clear();
  zeileBegonnen_ = false;
}

bool CsvLeser::zeichen(char c) {
  if (inAnf_) {
    if (c == '"') { inAnf_ = false; nachAnf_ = true; }  // Ende oder verdoppeltes "
    else feld_ += c;
    return false;
  }
  if (nachAnf_ && c == '"') {  // "" innerhalb des Feldes
    feld_ += '"';
    inAnf_ = true;
    nachAnf_ = false;
    return false;
  }
  nachAnf_ = false;
  if (c == '\r') return false;  // \r außerhalb von Anführungszeichen ignorieren
  if (c == '\n') {
    if (!zeileBegonnen_ && feld_.empty() && aktuell_.empty()) return false;  // Leerzeile
    zeileAbschliessen();
    return true;
  }
  zeileBegonnen_ = true;
  if (c == ';') feldAbschliessen();
  else if (c == '"' && feld_.empty()) inAnf_ = true;
  else feld_ += c;
  return false;
}

bool CsvLeser::ende() {
  if (!zeileBegonnen_ && feld_.empty() && aktuell_.empty()) return false;
  zeileAbschliessen();
  return true;
}

// ---- Prüfung ----------------------------------------------------------------
size_t utf8Laenge(const std::string &s) {
  size_t n = 0;
  for (unsigned char c : s)
    if ((c & 0xC0) != 0x80) n++;
  return n;
}

std::string textBereinigen(const std::string &s) {
  std::string r;
  for (size_t i = 0; i < s.size(); i++) {
    unsigned char c = s[i];
    if (c == '\r') {
      r += '\n';
      if (i + 1 < s.size() && s[i + 1] == '\n') i++;
    } else if (c < 0x20 && c != '\n' && c != '\t') {
      continue;  // Steuerzeichen weg
    } else if (c == 0x7F) {
      continue;
    } else {
      r += (char)c;
    }
  }
  size_t a = r.find_first_not_of(" \t\n");
  if (a == std::string::npos) return "";
  size_t b = r.find_last_not_of(" \t\n");
  return r.substr(a, b - a + 1);
}

bool antwortPruefen(const Frage *fragen, int n, std::vector<std::string> &werte, std::string &fehler) {
  if ((int)werte.size() != n) { fehler = "Falsche Anzahl Felder"; return false; }
  for (int i = 0; i < n; i++) {
    const Frage &f = fragen[i];
    std::string &w = werte[i];
    if (f.typ == Typ::TEXT) w = textBereinigen(w);
    if (w.empty()) {
      if (f.pflicht) { fehler = std::string("Bitte beantworte: ") + f.text; return false; }
      continue;
    }
    switch (f.typ) {
      case Typ::STERNE:
        if (w.size() != 1 || w[0] < '1' || w[0] > '5') { fehler = std::string("Ungültiger Wert bei: ") + f.text; return false; }
        break;
      case Typ::AUSWAHL: {
        bool ok = false;
        for (int k = 0; k < f.anzahlOptionen; k++)
          if (w == f.optionen[k]) ok = true;
        if (!ok) { fehler = std::string("Ungültige Auswahl bei: ") + f.text; return false; }
        break;
      }
      case Typ::TEXT:
        // Bytelänge zusätzlich begrenzen: ungültiges UTF-8 (z. B. nur Folgebytes 0x80) zählt sonst als Länge 0
        if ((int)utf8Laenge(w) > f.maxLaenge || w.size() > 4 * (size_t)f.maxLaenge) {
          fehler = std::string("Text zu lang (max. ") + std::to_string(f.maxLaenge) + " Zeichen) bei: " + f.text;
          return false;
        }
        break;
    }
  }
  return true;
}

// ---- Statistik ------------------------------------------------------------
void Statistik::init(const Frage *fragen, int n) {
  anzahl = 0;
  summe.assign(n, 0);
  zahl.assign(n, 0);
  optionZaehler.assign(n, {});
  for (int i = 0; i < n; i++)
    if (fragen[i].typ == Typ::AUSWAHL) optionZaehler[i].assign(fragen[i].anzahlOptionen, 0);
}

void statistikAufnehmen(Statistik &st, const Frage *fragen, int n, const std::vector<std::string> &zeile) {
  if ((int)zeile.size() < n + 1) return;  // kaputte Zeile überspringen
  st.anzahl++;
  for (int i = 0; i < n; i++) {
    const std::string &w = zeile[i + 1];
    if (w.empty()) continue;
    if (fragen[i].typ == Typ::STERNE && w.size() == 1 && w[0] >= '1' && w[0] <= '5') {
      st.summe[i] += w[0] - '0';
      st.zahl[i]++;
    } else if (fragen[i].typ == Typ::AUSWAHL) {
      for (int k = 0; k < fragen[i].anzahlOptionen; k++)
        if (w == fragen[i].optionen[k]) st.optionZaehler[i][k]++;
    }
  }
}

double mittel(const Statistik &st, int i) {
  if (i < 0 || i >= (int)st.zahl.size() || st.zahl[i] == 0) return -1;
  return (double)st.summe[i] / st.zahl[i];
}

std::string zahlDeutsch(double wert, int nachkomma) {
  char puf[32];
  snprintf(puf, sizeof puf, "%.*f", nachkomma, wert);
  std::string r = puf;
  for (char &c : r)
    if (c == '.') c = ',';
  return r;
}

int smileyStufe(double schnitt) {
  if (schnitt < 0) return 0;
  if (schnitt >= 4.0 - 1e-9) return 3;
  if (schnitt >= 3.0 - 1e-9) return 2;
  return 1;
}

std::string htmlEscape(const std::string &s) {
  std::string r;
  for (char c : s) {
    switch (c) {
      case '&': r += "&amp;"; break;
      case '<': r += "&lt;"; break;
      case '>': r += "&gt;"; break;
      case '"': r += "&quot;"; break;
      case '\'': r += "&#39;"; break;
      default: r += c;
    }
  }
  return r;
}

static std::string qrMaskieren(const std::string &s) {
  std::string r;
  for (char c : s) {
    if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') r += '\\';
    r += c;
  }
  return r;
}

std::string wlanQrText(const std::string &ssid, const std::string &passwort) {
  if (passwort.empty()) return "WIFI:T:nopass;S:" + qrMaskieren(ssid) + ";;";
  return "WIFI:T:WPA;S:" + qrMaskieren(ssid) + ";P:" + qrMaskieren(passwort) + ";;";
}

size_t dnsAntwort(const uint8_t *q, size_t len, uint8_t *a, size_t max, const uint8_t ip[4], uint32_t ttl) {
  if (len < 12) return 0;
  if (q[2] & 0x80) return 0;                    // schon eine Antwort
  if (((q[2] >> 3) & 0x0F) != 0) return 0;     // nur normale Abfragen (OPCODE 0)
  if (q[4] != 0 || q[5] != 1) return 0;         // genau eine Frage; ARCOUNT (EDNS) ist egal
  size_t p = 12;                                // Name: Labels bis zur 0
  while (p < len && q[p] != 0) {
    if (q[p] > 63) return 0;                    // Zeiger/Unsinn in der Frage
    p += q[p] + 1;
  }
  if (p + 5 > len) return 0;                    // 0-Byte + QTYPE + QCLASS fehlen
  size_t frageEnde = p + 5;
  uint16_t typ = (q[p + 1] << 8) | q[p + 2], klasse = (q[p + 3] << 8) | q[p + 4];
  bool mitIp = (typ == 1 || typ == 255) && klasse == 1;  // A oder ANY, Klasse IN
  size_t n = frageEnde + (mitIp ? 16 : 0);
  if (n > max) return 0;
  for (size_t i = 0; i < frageEnde; i++) a[i] = q[i];
  a[2] = 0x84 | (q[2] & 0x01);                  // Antwort, autoritativ, RD übernehmen
  a[3] = 0x80;                                  // RA, RCODE 0
  a[6] = 0, a[7] = mitIp ? 1 : 0;               // ANCOUNT
  a[8] = a[9] = a[10] = a[11] = 0;              // NSCOUNT, ARCOUNT (kein OPT zurück)
  if (mitIp) {
    uint8_t *r = a + frageEnde;
    const uint8_t rr[16] = {0xC0, 0x0C, 0, 1, 0, 1, (uint8_t)(ttl >> 24), (uint8_t)(ttl >> 16), (uint8_t)(ttl >> 8), (uint8_t)ttl,
                            0, 4, ip[0], ip[1], ip[2], ip[3]};
    for (int i = 0; i < 16; i++) r[i] = rr[i];
  }
  return n;
}

bool dnsFrageLesen(const uint8_t *q, size_t len, std::string &name, uint16_t &typ) {
  name.clear();
  typ = 0;
  if (len < 12) return false;
  size_t p = 12;
  while (p < len && q[p] != 0) {
    if (q[p] > 63 || p + 1 + q[p] > len) return false;
    if (!name.empty()) name += '.';
    for (size_t i = p + 1; i <= p + q[p]; i++) name += (q[i] > 32 && q[i] < 127) ? (char)q[i] : '?';
    p += q[p] + 1;
  }
  if (p + 3 > len) return false;
  typ = (q[p + 1] << 8) | q[p + 2];
  if (name.empty()) name = ".";
  return true;
}

std::string dnsTypName(uint16_t typ) {
  switch (typ) {
    case 1: return "A";
    case 5: return "CNAME";
    case 12: return "PTR";
    case 28: return "AAAA";
    case 64: return "SVCB";
    case 65: return "HTTPS";
    case 255: return "ANY";
    default: return "TYP" + std::to_string(typ);
  }
}

std::string ohneFormelschutz(const std::string &s) {
  if (s.size() >= 2 && s[0] == '\'' && (s[1] == '=' || s[1] == '+' || s[1] == '-' || s[1] == '@')) return s.substr(1);
  return s;
}
