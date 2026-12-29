// Kursbewertung auf dem ESP32-2432S028 (CYD): eigener WLAN-Zugangspunkt mit
// Captive Portal, anonyme Bewertungsseite, Speicherung als CSV in LittleFS,
// Admin-Seite mit PIN und Display mit WLAN-QR-Code bzw. Auswertung.
#include <Arduino.h>
#include <LittleFS.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_netif.h>
#include <esp_netif_sta_list.h>
#include <esp_wifi.h>
#include <dhcpserver/dhcpserver.h>  // dhcps_lease_t (Adressbereich)
#include <unistd.h>  // truncate()
#include <qrcode.h>  // QR-Generator aus dem ESP32-Core (ESP-IDF, intern Nayuki qrcodegen)

#include <algorithm>
#include <functional>

#include "generiert.h"  // Fragen + HTML-Seite, erzeugt von werkzeug/erzeugen.py
#include "kern.h"
#include "konfig.h"

// ---- Hardware ------------------------------------------------------------------
const int PIN_BL = 21, PIN_BOOT = 0;
const int T_CLK = 25, T_MISO = 39, T_MOSI = 32, T_CS = 33, T_IRQ = 36;  // XPT2046 (CYD-Standard)
const int BREITE = 320, HOEHE = 240, STREIFEN_H = 40;
const char *CSV_PFAD = "/antworten.csv";
const IPAddress AP_IP(AP_IP_BYTES[0], AP_IP_BYTES[1], AP_IP_BYTES[2], AP_IP_BYTES[3]);  // konfig.h
const String AP_URL = "http://" + AP_IP.toString() + "/";

TFT_eSPI tft;
TFT_eSprite streifen(&tft);  // 320x40 für flackerfreies Feuerwerk
SPIClass touchSpi(VSPI);     // Touch hat einen eigenen SPI-Bus (TFT liegt auf HSPI)
WebServer server(80);
WiFiUDP dnsUdp;  // eigener Captive-Portal-DNS (der DNSServer aus Core 2.0.17 beantwortet EDNS-Anfragen von Android leer)

Statistik stand;
bool kopfPasst = true;

// ---- Anzeige-Zustand -------------------------------------------------------------
enum Ansicht { START, AUSWERTUNG, SEITE };  // A, B (Admin-Modus), C (Seite-QR)
Ansicht ansicht = START;
bool neuZeichnen = true;  // ganze Ansicht neu
bool zahlNeu = false;     // nur Antwortzahl (Ansicht A)
bool loeschWartet = false;
uint32_t loeschStart = 0;
bool feuerwerkMoeglich = false, feuerwerkLaeuft = false;
uint32_t feuerwerkStart = 0, feuerwerkBild = 0;
uint32_t feuerwerkBilder = 0, feuerwerkMaxUs = 0;  // Bildrate fürs Serial-Log

// Knopf-Fläche (in beiden Ansichten gleich: unten rechts)
const int KN_X = 212, KN_Y = 194, KN_W = 102, KN_H = 42;
// Ansicht A: zwei schmale Icon-Knöpfe, spiegelbildlich je 6 px vom Rand (links Seite-QR, rechts Auswertung)
const int KA_W = 56, KA_X_L = 6, KA_X_R = 320 - 6 - KA_W;

// Farben
const uint16_t C_AKZENT = 0x2BCD;  // Petrol
const uint16_t C_DUNKEL = 0x10A2;
const uint16_t C_GRAU = 0x8410;

// =============================================================================
// Auto-Rauswurf nach Abgabe (MACs nur im RAM, nie mit Antwort verknüpft)
// =============================================================================
struct Geraet {
  uint8_t mac[6];
  uint32_t zeit;
  bool aktiv;
};
Geraet rauswurf[12];  // zeit = Fälligkeit
Geraet gesperrt[40];  // zeit = Beginn der Sperre
portMUX_TYPE geraeteMux = portMUX_INITIALIZER_UNLOCKED;

static void eintragen(Geraet *liste, int n, const uint8_t *mac, uint32_t zeit) {
  int frei = -1;
  for (int i = 0; i < n; i++) {
    if (liste[i].aktiv && memcmp(liste[i].mac, mac, 6) == 0) { liste[i].zeit = zeit; return; }
    if (!liste[i].aktiv && frei < 0) frei = i;
  }
  if (frei < 0) {  // voll: ältesten überschreiben
    frei = 0;
    for (int i = 1; i < n; i++)
      if (liste[i].zeit < liste[frei].zeit) frei = i;
  }
  memcpy(liste[frei].mac, mac, 6);
  liste[frei].zeit = zeit;
  liste[frei].aktiv = true;
}

// Client-IP -> MAC über die DHCP-Tabelle des Zugangspunkts
static bool macZuIp(IPAddress ip, uint8_t *mac) {
  wifi_sta_list_t wl;
  esp_netif_sta_list_t nl;
  if (esp_wifi_ap_get_sta_list(&wl) != ESP_OK) return false;
  if (esp_netif_get_sta_list(&wl, &nl) != ESP_OK) return false;
  for (int i = 0; i < nl.num; i++) {
    if (nl.sta[i].ip.addr == (uint32_t)ip) {
      memcpy(mac, nl.sta[i].mac, 6);
      return true;
    }
  }
  return false;
}

// Diagnose: Verbindungsbeginn je AID (Verbindungsnummer des AP, keine MAC) und letzter eigener Rauswurf
uint32_t verbundenSeit[16];
volatile uint32_t eigenerRauswurf = 0;

// Läuft im Event-Task: gesperrtes Gerät verbindet sich neu -> gleich wieder trennen
static void beiVerbindung(arduino_event_id_t, arduino_event_info_t info) {
  const uint8_t *mac = info.wifi_ap_staconnected.mac;
  uint32_t jetzt = millis();
  verbundenSeit[info.wifi_ap_staconnected.aid & 15] = jetzt;
  portENTER_CRITICAL(&geraeteMux);
  for (auto &g : gesperrt) {
    if (g.aktiv && jetzt - g.zeit < SPERRE_MS && memcmp(g.mac, mac, 6) == 0) {
      eintragen(rauswurf, 12, mac, jetzt + 1000);  // 1 s, damit die Anmeldung abgeschlossen ist
      break;
    }
  }
  portEXIT_CRITICAL(&geraeteMux);
  if (LOG_DIAG) Serial.printf("[WLAN] Client verbunden (Anzahl %d)\n", WiFi.softAPgetStationNum());  // bewusst ohne MAC
}

// Nur Diagnose: Trennung und vergebene DHCP-Adresse (ohne MAC). Core 2.0.17 (IDF 4.4) liefert beim Trennen
// keinen Grund (wifi_event_ap_stadisconnected_t hat nur mac/aid). Daher: Verbindungsdauer und ob WIR gerade
// per Rauswurf getrennt haben. Sonst trennte das Handy selbst oder die Inaktiv-Trennung (WLAN_INAKTIV_S).
static void beiTrennung(arduino_event_id_t, arduino_event_info_t info) {
  uint32_t jetzt = millis(), seit = verbundenSeit[info.wifi_ap_stadisconnected.aid & 15];
  bool wir = jetzt - eigenerRauswurf < 1000;
  Serial.printf("[WLAN] Client getrennt nach %u s (%s, Anzahl %d)\n", (unsigned)((jetzt - seit) / 1000),
                wir ? "Rauswurf nach Abgabe/Sperre" : "durch Handy oder Inaktiv-Trennung", WiFi.softAPgetStationNum());
}
static void beiIpVergabe(arduino_event_id_t, arduino_event_info_t info) {
  Serial.printf("[DHCP] Adresse vergeben: %s\n", IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());
}

static void rauswurfBearbeiten() {
  uint32_t jetzt = millis();
  uint8_t faellig[12][6];
  int n = 0;
  portENTER_CRITICAL(&geraeteMux);
  for (auto &g : rauswurf) {
    if (g.aktiv && (int32_t)(jetzt - g.zeit) >= 0) {
      memcpy(faellig[n++], g.mac, 6);
      g.aktiv = false;
    }
  }
  for (auto &g : gesperrt)
    if (g.aktiv && jetzt - g.zeit >= SPERRE_MS) g.aktiv = false;  // Sperre abgelaufen
  portEXIT_CRITICAL(&geraeteMux);
  for (int i = 0; i < n; i++) {
    uint16_t aid;
    if (esp_wifi_ap_get_sta_aid(faellig[i], &aid) == ESP_OK && aid != 0) {
      eigenerRauswurf = millis();
      esp_wifi_deauth_sta(aid);
      Serial.println("[WLAN] Geraet nach Abgabe getrennt");  // bewusst ohne MAC (Anonymität)
    }
  }
}

// =============================================================================
// CSV / LittleFS
// =============================================================================
// Ruft fuerZeile(nr, felder) für jede Zeile auf (nr 0 = Kopfzeile)
static void csvLesen(const std::function<void(int, const std::vector<std::string> &)> &fuerZeile) {
  File f = LittleFS.open(CSV_PFAD, FILE_READ);
  if (!f) return;
  CsvLeser leser;
  uint8_t puf[256];
  int nr = 0;
  int n;
  while ((n = f.read(puf, sizeof puf)) > 0) {
    for (int i = 0; i < n; i++)
      if (leser.zeichen((char)puf[i])) fuerZeile(nr++, leser.felder());
  }
  if (leser.ende()) fuerZeile(nr++, leser.felder());
  f.close();
}

static bool kopfSchreiben() {
  File f = LittleFS.open(CSV_PFAD, FILE_WRITE);
  if (!f) return false;
  std::string k = csvKopf(FRAGEN, ANZAHL_FRAGEN);
  size_t w = f.write((const uint8_t *)k.data(), k.size());
  f.close();
  return w == k.size();
}

static void statistikLaden() {
  stand.init(FRAGEN, ANZAHL_FRAGEN);
  kopfPasst = true;
  csvLesen([](int nr, const std::vector<std::string> &z) {
    if (nr == 0) {
      bool ok = (int)z.size() == ANZAHL_FRAGEN + 1 && z[0] == "\xEF\xBB\xBF" "Nr";
      for (int i = 0; ok && i < ANZAHL_FRAGEN; i++) ok = z[i + 1] == FRAGEN[i].text;
      kopfPasst = ok;
      return;
    }
    statistikAufnehmen(stand, FRAGEN, ANZAHL_FRAGEN, z);
  });
}

static void allesLoeschen() {
  LittleFS.remove(CSV_PFAD);
  kopfSchreiben();
  statistikLaden();
  Serial.println("[CSV] Alle Antworten geloescht (per Web + BOOT-Knopf bestaetigt)");
}

// =============================================================================
// Display
// =============================================================================
// Text mit deutschen Umlauten (die TFT-Schriften kennen nur ASCII): Grundbuchstabe + zwei Punkte
static String umlautFrei(const char *s) {
  String r;
  for (const char *p = s; *p; p++) {
    if ((uint8_t)p[0] == 0xC3 && p[1]) {
      switch ((uint8_t)p[1]) {
        case 0xA4: r += 'a'; break;
        case 0xB6: r += 'o'; break;
        case 0xBC: r += 'u'; break;
        case 0x84: r += 'A'; break;
        case 0x96: r += 'O'; break;
        case 0x9C: r += 'U'; break;
        case 0x9F: r += "ss"; break;
        default: r += '?';
      }
      p++;
    } else {
      r += *p;
    }
  }
  return r;
}

// Zeichnet Text mittig bei (mx, y) inkl. Umlaut-Punkten
static void textMitte(const char *s, int mx, int y, int font, uint16_t farbe, uint16_t grund) {
  String ascii = umlautFrei(s);
  int x = mx - tft.textWidth(ascii, font) / 2;
  tft.setTextColor(farbe, grund);
  tft.setTextDatum(TL_DATUM);
  int h = tft.fontHeight(font);
  for (const char *p = s; *p; p++) {
    char ein[2] = {*p, 0};
    bool punkte = false;
    if ((uint8_t)p[0] == 0xC3 && p[1]) {
      String u = umlautFrei(String(p).substring(0, 2).c_str());
      ein[0] = u[0];
      punkte = u != "ss";
      if (!punkte) { tft.drawString("ss", x, y, font); x += tft.textWidth("ss", font); p++; continue; }
      p++;
    }
    int w = tft.textWidth(ein, font);
    tft.drawString(ein, x, y, font);
    if (punkte) {  // zwei kleine Punkte über dem Buchstaben
      int d = max(2, h / 12), py = y + h / 6 - d;
      tft.fillRect(x + w / 2 - 2 * d, py, d, d, farbe);
      tft.fillRect(x + w / 2 + d, py, d, d, farbe);
    }
    x += w;
  }
}

// ---- Farb-Look (Runde 7): Verlauf, Gold-Überschrift, plastische Icon-Knöpfe -------------------------
// Texte auf dem Verlauf werden transparent gezeichnet (Vorder- = Hintergrundfarbe in textMitte/setTextColor).
static uint16_t verlaufFarbe(int y) {  // Nachtblau oben -> Violett unten
  int t = y * 255 / (HOEHE - 1);
  return tft.color565(10 + 55 * t / 255, 18 + 6 * t / 255, 55 + 50 * t / 255);
}
static void hintergrund(int x, int y, int w, int h) {
  for (int i = y; i < y + h; i++) tft.drawFastHLine(x, i, w, verlaufFarbe(i));
}
static uint16_t goldFarbe() { return tft.color565(255, 200, 40); }
static uint16_t hellFarbe() { return tft.color565(200, 205, 235); }

// Überschrift in Gold mit leichtem Schatten
static void titelZeichnen(const char *s, int y) {
  uint16_t schatten = tft.color565(5, 8, 25);
  textMitte(s, BREITE / 2 + 2, y + 2, 4, schatten, schatten);
  textMitte(s, BREITE / 2, y, 4, goldFarbe(), goldFarbe());
}

// Statische Sterne-Pixel (A und C): feste Pseudo-Zufallspositionen, nie über QR-Rahmen, Überschrift,
// Fußzeile oder die Textspalten neben dem QR (y 76–148).
static void sterneZeichnen() {
  uint32_t z = 12345;
  for (int i = 0; i < 60; i++) {
    z = z * 1103515245 + 12345;
    int x = (z >> 8) % BREITE;
    z = z * 1103515245 + 12345;
    int y = 30 + (z >> 8) % 158;
    bool neben = x < 72 || x > 249;
    if (!neben || (y > 76 && y < 148)) continue;
    uint16_t c = (i % 3 == 0) ? goldFarbe() : hellFarbe();
    tft.drawPixel(x, y, c);
    if (i % 7 == 0) {  // ein paar größere Sterne als kleines Kreuz
      tft.drawPixel(x - 1, y, c), tft.drawPixel(x + 1, y, c), tft.drawPixel(x, y - 1, c), tft.drawPixel(x, y + 1, c);
    }
  }
}

// Icon-Knopf 56x42, plastisch (dunkle Unterkante, helle Oberkante), je Funktion eigene Farbe.
// Symbol: 0 = QR (Türkis), 1 = Balken/Auswertung (Orange), 2 = Pfeil zurück (Violett). Rechts immer x = KA_X_R.
enum Symbol { SYM_QR, SYM_BALKEN, SYM_ZURUECK };
static void iconKnopfZeichnen(int x, Symbol sym) {
  const uint8_t farbe[3][3] = {{0, 175, 185}, {240, 130, 30}, {140, 80, 220}};
  const uint8_t *f = farbe[sym];
  tft.fillRoundRect(x, KN_Y, KA_W, KN_H, 8, tft.color565(f[0] / 2, f[1] / 2, f[2] / 2));      // Unterkante
  tft.fillRoundRect(x, KN_Y, KA_W, KN_H - 3, 8, tft.color565(f[0], f[1], f[2]));             // Fläche
  tft.fillRoundRect(x + 5, KN_Y + 2, KA_W - 10, 5, 2,                                          // helle Oberkante
                    tft.color565(f[0] + (255 - f[0]) / 2, f[1] + (255 - f[1]) / 2, f[2] + (255 - f[2]) / 2));
  int mx = x + KA_W / 2, my = KN_Y + KN_H / 2;
  if (sym == SYM_QR) {  // QR-Symbol: 26x26, drei Positionsquadrate + ein paar Punkte
    int x0 = mx - 13, y0 = my - 12;
    const int ecke[3][2] = {{0, 0}, {17, 0}, {0, 17}};
    for (auto &e : ecke) {
      tft.drawRect(x0 + e[0], y0 + e[1], 9, 9, TFT_WHITE);
      tft.fillRect(x0 + e[0] + 3, y0 + e[1] + 3, 3, 3, TFT_WHITE);
    }
    const int punkt[6][2] = {{12, 2}, {12, 12}, {18, 12}, {22, 18}, {14, 22}, {20, 23}};
    for (auto &p : punkt) tft.fillRect(x0 + p[0], y0 + p[1], 3, 3, TFT_WHITE);
  } else if (sym == SYM_BALKEN) {  // Balkendiagramm: 3 Balken + Grundlinie
    int basis = my + 11;
    const int hoehe[3] = {10, 22, 16};
    for (int i = 0; i < 3; i++) tft.fillRect(mx - 13 + i * 9, basis - hoehe[i], 7, hoehe[i], TFT_WHITE);
    tft.drawFastHLine(mx - 15, basis, 30, TFT_WHITE);
  } else {  // Pfeil nach links: Dreieck + Schaft
    tft.fillTriangle(mx - 15, my, mx - 3, my - 11, mx - 3, my + 11, TFT_WHITE);
    tft.fillRect(mx - 4, my - 4, 18, 8, TFT_WHITE);
  }
}

// Ein QR-Code mittig (Version 3, 29 Module) -> Skalierung 5 = 145 px, Kasten ab QR_Y = 38.
// Weiße Ruhezone 2 Module (10 px) rundum, darum 3 px Türkis-Rahmen (Glow). Code selbst bleibt schwarz auf weiß.
// Der Generator ruft qrZeichnen ohne Kontext auf, daher die Position als globale Variable.
const int QR_Y = 38, QR_KASTEN = 145, QR_SKALA_MAX = 5;
static int qrMitteX = 80;
static void qrZeichnen(esp_qrcode_handle_t qr) {
  int n = esp_qrcode_get_size(qr);
  int skala = std::min(QR_KASTEN / n, QR_SKALA_MAX);  // gleiche Skalierung für beide Codes
  int x0 = qrMitteX - n * skala / 2, y0 = QR_Y + (QR_KASTEN - n * skala) / 2;
  int w = n * skala, rz = 2 * skala;  // Ruhezone 2 Module
  tft.fillRoundRect(x0 - rz - 3, y0 - rz - 3, w + 2 * rz + 6, w + 2 * rz + 6, 4, tft.color565(0, 120, 140));  // Glow außen
  tft.fillRect(x0 - rz - 2, y0 - rz - 2, w + 2 * rz + 4, w + 2 * rz + 4, tft.color565(0, 220, 230));         // Rahmen
  tft.fillRect(x0 - rz, y0 - rz, w + 2 * rz, w + 2 * rz, TFT_WHITE);                                         // Ruhezone
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (esp_qrcode_get_module(qr, x, y)) tft.fillRect(x0 + x * skala, y0 + y * skala, skala, skala, TFT_BLACK);
  Serial.printf("[DISPLAY] QR-Code gezeichnet: Version %d, %dx%d Module, Skalierung %d px = %d px breit\n", (n - 17) / 4, n, n, skala, n * skala);
}

static void qrErzeugen(const char *text, int mitteX, int ecc = ESP_QRCODE_ECC_MED) {
  qrMitteX = mitteX;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qrZeichnen;
  cfg.qrcode_ecc_level = ecc;
  if (esp_qrcode_generate(&cfg, text) != ESP_OK) Serial.printf("[DISPLAY] FEHLER: QR-Code nicht erzeugt (%s)\n", text);
}

// Ansicht A: links neben dem QR „Seite kommt von selbst“, rechts „Antworten“ + Zahl, je mittig im Raum
// zwischen Rand und QR-Rahmen (Rahmen x 75–245) und auf QR-Mitte zentriert.
const int FUSS_Y = KN_Y + (KN_H - 16) / 2;
const int QR_RAHMEN_L = BREITE / 2 - QR_KASTEN / 2 - 13, QR_RAHMEN_R = BREITE / 2 + QR_KASTEN / 2 + 13;
const int SEITE_L = QR_RAHMEN_L / 2, SEITE_R = (QR_RAHMEN_R + BREITE) / 2, QR_MITTE_Y = QR_Y + QR_KASTEN / 2;

static void zahlStartZeichnen() {
  int x = QR_RAHMEN_R + 2;
  hintergrund(x, QR_MITTE_Y - 20, BREITE - x, 48);  // Verlauf an dieser Stelle wiederherstellen
  textMitte("Antworten", SEITE_R, QR_MITTE_Y - 18, 2, hellFarbe(), hellFarbe());
  String z = String(stand.anzahl);
  textMitte(z.c_str(), SEITE_R, QR_MITTE_Y + 2, 4, goldFarbe(), goldFarbe());
}

static void startZeichnen() {
  hintergrund(0, 0, BREITE, HOEHE);
  sterneZeichnen();
  // Überschrift: längste Fassung, die in Font 4 passt
  const char *titel[3] = {"WLAN verbinden - Seite öffnet sich von selbst", "WLAN verbinden - Seite kommt von selbst", "WLAN verbinden"};
  int t = 0;
  while (t < 2 && tft.textWidth(umlautFrei(titel[t]), 4) > BREITE - 12) t++;
  titelZeichnen(titel[t], 0);
  Serial.printf("[DISPLAY] Ueberschrift: %s\n", umlautFrei(titel[t]).c_str());
  // Ein großer WLAN-QR-Code mittig
  std::string qrText = wlanQrText(WLAN_SSID, WLAN_PASSWORT);
  qrErzeugen(qrText.c_str(), BREITE / 2);
  // links daneben: Hinweis, falls die Kurzfassung der Überschrift gewählt wurde
  if (t == 2) {
    const char *hinweis[3] = {"Seite", "kommt", "von selbst"};
    for (int i = 0; i < 3; i++) textMitte(hinweis[i], SEITE_L, QR_MITTE_Y - 27 + i * 18, 2, hellFarbe(), hellFarbe());
  }
  zahlStartZeichnen();

  // Fußzeile: links Icon „Seite-QR“ (-> Ansicht C), rechts Icon „Auswertung“, dazwischen der Text-Fallback.
  // Breite zur Laufzeit messen: passt „sonst im Browser:“ nicht sicher zwischen die Knöpfe, nur die Adresse.
  iconKnopfZeichnen(KA_X_L, SYM_QR);
  iconKnopfZeichnen(KA_X_R, SYM_BALKEN);
  int platz = KA_X_R - (KA_X_L + KA_W) - 16;  // 8 px Abstand je Seite
  String ip = AP_IP.toString();
  int wText = tft.textWidth("sonst im Browser:", 2), wIp = tft.textWidth(ip, 2);
  bool zweiZeilen = wText <= platz && wIp <= platz;
  if (zweiZeilen) {
    textMitte("sonst im Browser:", BREITE / 2, KN_Y + 5, 2, hellFarbe(), hellFarbe());
    textMitte(ip.c_str(), BREITE / 2, KN_Y + 23, 2, TFT_WHITE, TFT_WHITE);
  } else {
    textMitte(ip.c_str(), BREITE / 2, FUSS_Y, wIp <= platz ? 2 : 1, TFT_WHITE, TFT_WHITE);
  }
  Serial.printf("[DISPLAY] Fusszeile: Platz %d px, Text %d px, Adresse %d px -> %s\n", platz, wText, wIp,
                zweiZeilen ? "zwei Zeilen" : "nur Adresse");
}

// Ansicht C: QR-Code der Bewertungsseite (für Handys, bei denen sich das Portal nicht öffnet, z. B. iPhone)
static void seiteQrZeichnen() {
  hintergrund(0, 0, BREITE, HOEHE);
  sterneZeichnen();
  titelZeichnen("Seite öffnen", 0);                              // Stil wie Ansicht A
  qrErzeugen(AP_URL.c_str(), BREITE / 2, ESP_QRCODE_ECC_HIGH);  // HIGH -> Version 3, gleich groß wie der WLAN-Code
  tft.setTextColor(hellFarbe());                                 // transparent auf dem Verlauf
  tft.drawString("Erst mit dem WLAN verbinden", 8, FUSS_Y, 2);
  iconKnopfZeichnen(KA_X_R, SYM_ZURUECK);
}

static uint16_t stufenFarbe(int stufe) {
  switch (stufe) {
    case 3: return tft.color565(60, 200, 90);
    case 2: return tft.color565(245, 200, 40);
    case 1: return tft.color565(225, 60, 50);
    default: return tft.color565(110, 110, 110);
  }
}

// Balkenfarbe nach Wert 1..5: Rot -> Gelb (3) -> Grün (5), stufenlos
static uint16_t wertFarbe(double m) {
  double t = std::max(0.0, std::min(1.0, (m - 1) / 4));
  if (t < 0.5) return tft.color565(230, (int)(60 + 340 * t), 50);           // Rot -> Gelb
  return tft.color565((int)(230 - 400 * (t - 0.5)), 230 - (int)(40 * (t - 0.5)), (int)(50 + 60 * (t - 0.5)));  // Gelb -> Grün
}

static void smileyZeichnen(int cx, int cy, int r, int stufe) {
  uint16_t farbe = stufenFarbe(stufe);
  tft.fillCircle(cx, cy, r, farbe);
  tft.drawCircle(cx, cy, r, TFT_BLACK);
  uint16_t ink = stufe == 0 ? tft.color565(60, 60, 60) : TFT_BLACK;
  tft.fillCircle(cx - r / 3, cy - r / 4, r / 8, ink);
  tft.fillCircle(cx + r / 3, cy - r / 4, r / 8, ink);
  // Mund als Parabel aus dicken Punkten: lachend / neutral / traurig
  int b = r / 2;
  for (int dx = -b; dx <= b; dx++) {
    float q = (float)(dx * dx) / (b * b);
    int y;
    if (stufe == 3) y = cy + r / 2 - (int)(q * r / 4);       // Mundwinkel oben
    else if (stufe == 1) y = cy + r / 3 + (int)(q * r / 4);  // Mundwinkel unten
    else y = cy + r * 2 / 5;                                 // gerade (neutral / keine Daten)
    tft.fillCircle(cx + dx, y, 3, ink);
  }
}

static void auswertungZeichnen() {
  hintergrund(0, 0, BREITE, HOEHE);
  tft.setTextColor(hellFarbe());  // ein Argument = transparent auf dem Verlauf
  tft.drawString("Antworten", 8, 6, 2);
  tft.setTextColor(tft.color565(5, 8, 25));  // Schatten
  tft.drawString(String(stand.anzahl), 10, 28, 6);
  tft.setTextColor(goldFarbe());
  tft.drawString(String(stand.anzahl), 8, 26, 6);

  double gesamt = mittel(stand, INDEX_GESAMT);
  smileyZeichnen(250, 56, 46, smileyStufe(gesamt));
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(TFT_WHITE);
  tft.drawString(gesamt < 0 ? String("noch keine") : String("Gesamt ") + zahlDeutsch(gesamt).c_str(), 250, 108, 2);
  tft.setTextDatum(TL_DATUM);

  // Balken je Sternefrage
  int y = 92;
  for (int i = 0; i < ANZAHL_FRAGEN && y < 190; i++) {
    if (FRAGEN[i].typ != Typ::STERNE) continue;
    double m = mittel(stand, i);
    tft.setTextColor(TFT_WHITE);
    tft.drawString(FRAGEN[i].kurz, 4, y, 2);
    tft.fillRoundRect(66, y + 3, 100, 11, 3, tft.color565(40, 35, 70));
    if (m >= 0) tft.fillRoundRect(66, y + 3, (int)(m / 5.0 * 100 + 0.5), 11, 3, wertFarbe(m));
    tft.drawString(m < 0 ? String("-") : String(zahlDeutsch(m).c_str()), 172, y, 2);
    y += 19;
  }
  // Auswahlfragen (Tempo): Verteilung als kurze Zeilen
  for (int i = 0; i < ANZAHL_FRAGEN; i++) {
    if (FRAGEN[i].typ != Typ::AUSWAHL) continue;
    String z = String(FRAGEN[i].kurz) + ":";
    for (int k = 0; k < FRAGEN[i].anzahlOptionen; k++)
      z += String(" ") + umlautFrei(FRAGEN[i].optionen[k]) + " " + stand.optionZaehler[i][k];
    tft.setTextColor(hellFarbe());
    // Zeile ggf. auf zwei Zeilen à max. 205 px verteilen
    int y2 = y + 4;
    while (z.length() && y2 < HOEHE - 8) {
      int len = z.length();
      while (len > 0 && tft.textWidth(z.substring(0, len), 1) > 205) len = z.lastIndexOf(' ', len - 1);
      if (len <= 0) len = z.length();
      tft.drawString(z.substring(0, len), 4, y2, 1);
      z = z.substring(len);
      z.trim();
      y2 += 11;
    }
    y = y2;
  }
  iconKnopfZeichnen(KA_X_R, SYM_ZURUECK);
}

static void loeschHinweisZeichnen(int rest) {
  static int alt = -1;
  if (rest == alt && !neuZeichnen) return;
  if (neuZeichnen || alt < 0) {
    tft.fillScreen(tft.color565(170, 30, 30));
    textMitte("Zum Löschen", BREITE / 2, 30, 4, TFT_WHITE, tft.color565(170, 30, 30));
    textMitte("BOOT drücken", BREITE / 2, 64, 4, TFT_WHITE, tft.color565(170, 30, 30));
    textMitte("(Knopf links neben USB)", BREITE / 2, 200, 2, TFT_WHITE, tft.color565(170, 30, 30));
    neuZeichnen = false;
  }
  tft.fillRect(100, 110, 120, 60, tft.color565(170, 30, 30));
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(TFT_WHITE, tft.color565(170, 30, 30));
  tft.drawString(String(rest), BREITE / 2, 116, 6);
  tft.setTextDatum(TL_DATUM);
  alt = rest;
}

// ---- Feuerwerk (immer identisch, unabhängig von der Bewertung) ---------------------
// Vollbild auf Schwarz, 5 Raketen mit Aufstiegsspur, große Explosionen, zum Schluss "DANKE!".
// Alle Positionen werden direkt aus der Zeit berechnet -> deterministisch. Gezeichnet wird in
// 320x40-Streifen (Sprite) -> flackerfrei, ohne 150 KB für ein ganzes Bild.
const int RAKETEN = 5, FUNKEN_AUSSEN = 32, FUNKEN_INNEN = 16, SPUR = 10;
const float F_START[RAKETEN] = {0.0f, 0.4f, 0.8f, 1.2f, 1.6f};
const float F_X[RAKETEN] = {90, 232, 160, 70, 250}, F_Y[RAKETEN] = {85, 70, 105, 60, 100};
const float F_RADIUS[RAKETEN] = {85, 90, 100, 75, 85};
const float STEIGZEIT = 0.7f, GLUEHZEIT = 2.0f, SCHWERKRAFT = 18.0f;
const float DANKE_AB = 3.0f, FEUERWERK_DAUER = 4.8f;
// kräftige, gesättigte Farben: außen / innen
const uint8_t PALETTE[RAKETEN][2][3] = {
    {{255, 30, 30}, {255, 200, 0}},    // rot / gold
    {{0, 220, 255}, {40, 90, 255}},    // türkis / blau
    {{255, 0, 200}, {255, 255, 255}},  // magenta / weiß
    {{40, 255, 60}, {255, 255, 0}},    // grün / gelb
    {{255, 120, 0}, {170, 60, 255}}};  // orange / lila

struct Punkt {
  int16_t x, y;
  uint8_t g;  // Kantenlänge
  uint16_t farbe;
};

static uint16_t farbeHell(const uint8_t *c, float hell) { return tft.color565(c[0] * hell, c[1] * hell, c[2] * hell); }

// Höhe der steigenden Rakete r zum Anteil p (0..1) der Steigzeit, zum Ende hin langsamer
static float steigY(int r, float p) { return HOEHE + 5 - (HOEHE + 5 - F_Y[r]) * (1 - (1 - p) * (1 - p)); }

static void feuerwerkFrame(float t) {
  static Punkt punkte[RAKETEN * (FUNKEN_AUSSEN + FUNKEN_INNEN + 1) + SPUR * RAKETEN];
  int n = 0;
  for (int r = 0; r < RAKETEN; r++) {
    float tr = t - F_START[r];
    if (tr < 0) continue;
    if (tr < STEIGZEIT) {  // Rakete steigt auf, mit sichtbarer Spur (ältere Positionen, dunkler)
      for (int s = 0; s < SPUR; s++) {
        float ps = (tr - s * 0.025f) / STEIGZEIT;
        if (ps < 0) break;
        float hell = 1.0f - s / (float)SPUR;
        punkte[n++] = {(int16_t)(F_X[r] - 1), (int16_t)steigY(r, ps), (uint8_t)(s == 0 ? 5 : s < 4 ? 3 : 2),
                       tft.color565(255 * hell, (200 - s * 12) * hell, (120 - s * 10) * hell)};
      }
      continue;
    }
    float te = tr - STEIGZEIT;
    if (te > GLUEHZEIT) continue;
    float q = te / GLUEHZEIT;
    float hell = 1.0f - q * q * q;               // lange hell, langsam ausblenden
    float ausdehnung = 1.0f - expf(-4.0f * te);  // schnell auf, dann gebremst (wie echte Funken)
    float sinken = SCHWERKRAFT * te * te;
    uint8_t g = q < 0.55f ? 4 : 3;
    if (te < 0.12f) punkte[n++] = {(int16_t)(F_X[r] - 6), (int16_t)(F_Y[r] - 6), 12, TFT_WHITE};  // Blitz
    for (int k = 0; k < FUNKEN_AUSSEN + FUNKEN_INNEN; k++) {
      bool aussen = k < FUNKEN_AUSSEN;
      float w = aussen ? k * 6.2832f / FUNKEN_AUSSEN + r * 0.25f : (k - FUNKEN_AUSSEN) * 6.2832f / FUNKEN_INNEN + r * 0.25f + 0.2f;
      float rad = F_RADIUS[r] * (aussen ? 1.0f : 0.55f) * ausdehnung;
      punkte[n++] = {(int16_t)(F_X[r] + cosf(w) * rad - g / 2), (int16_t)(F_Y[r] + sinf(w) * rad + sinken - g / 2), g,
                     farbeHell(PALETTE[r][aussen ? 0 : 1], hell)};
    }
  }

  // "DANKE!" groß in der Mitte (Font 4, dreifach skaliert), blendet ein
  float dHell = t < DANKE_AB ? 0 : std::min(1.0f, (t - DANKE_AB) / 0.4f);
  streifen.setTextFont(4);
  streifen.setTextSize(3);
  int dW = streifen.textWidth("DANKE!"), dH = streifen.fontHeight();
  if (dW > BREITE - 8) { streifen.setTextSize(2); dW = streifen.textWidth("DANKE!"); dH = streifen.fontHeight(); }
  int dX = (BREITE - dW) / 2, dY = (HOEHE - dH) / 2;

  for (int sy = 0; sy < HOEHE; sy += STREIFEN_H) {
    streifen.fillSprite(TFT_BLACK);
    for (int i = 0; i < n; i++) {
      const Punkt &p = punkte[i];
      if (p.y + p.g < sy || p.y >= sy + STREIFEN_H) continue;
      streifen.fillRect(p.x, p.y - sy, p.g, p.g, p.farbe);
    }
    if (dHell > 0 && dY + dH + 4 > sy && dY < sy + STREIFEN_H) {
      streifen.setTextColor(tft.color565(160 * dHell, 20 * dHell, 0));  // Schatten (transparent, ohne Hintergrund)
      streifen.drawString("DANKE!", dX + 4, dY + 4 - sy);
      streifen.setTextColor(tft.color565(255 * dHell, 215 * dHell, 0));  // gold
      streifen.drawString("DANKE!", dX, dY - sy);
    }
    streifen.pushSprite(0, sy);
  }
}

static void feuerwerkStarten() {
  if (!FEUERWERK || !feuerwerkMoeglich || feuerwerkLaeuft || loeschWartet) return;  // kein Stau
  feuerwerkLaeuft = true;
  feuerwerkStart = millis();
  feuerwerkBild = 0;
  feuerwerkBilder = feuerwerkMaxUs = 0;
}

// =============================================================================
// Web
// =============================================================================
static const char CSS[] PROGMEM =
    "<meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<style>body{margin:0;background:#f6f3ee;color:#2b2b2b;font:18px/1.5 system-ui,-apple-system,'Segoe UI',Roboto,sans-serif}"
    "main{max-width:760px;margin:0 auto;padding:16px}.karte{background:#fff;border:1px solid #e2ddd4;border-radius:14px;padding:16px;margin:0 0 14px}"
    "h1{font-size:1.6rem}table{border-collapse:collapse;width:100%}td,th{padding:6px 4px;border-bottom:1px solid #eee;text-align:left}"
    "button,.knopf{font:inherit;font-weight:700;color:#fff;background:#2a7a6f;border:0;border-radius:12px;padding:12px 18px;cursor:pointer;text-decoration:none;display:inline-block}"
    ".rot{background:#b3412e}input[type=password]{font:inherit;padding:10px;border:2px solid #e2ddd4;border-radius:10px;width:10em}"
    ".text{white-space:pre-wrap;border-left:4px solid #2a7a6f;padding:4px 10px;margin:8px 0;background:#fafafa}"
    ".warn{background:#fff6dc;border:1px solid #ecd28a;border-radius:12px;padding:12px}</style>";

// Diagnose: "[HTTP] GET connectivitycheck.gstatic.com/generate_204 -> 302" (ohne Parameter, also nie die PIN)
static void httpLog(int code) {
  if (!LOG_DIAG) return;
  HTTPMethod m = server.method();
  const char *name = m == HTTP_GET ? "GET" : m == HTTP_POST ? "POST" : m == HTTP_HEAD ? "HEAD" : "ANDERE";
  Serial.printf("[HTTP] %s %s%s -> %d\n", name, server.hostHeader().c_str(), server.uri().c_str(), code);
}

static void htmlSenden(int code, const String &titel, const String &inhalt) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "text/html; charset=utf-8",
              "<!doctype html><html lang='de'><head><title>" + titel + "</title>" + FPSTR(CSS) + "</head><body><main>" + inhalt +
                  "</main></body></html>");
  httpLog(code);
}

static void zumPortal() {
  server.sendHeader("Location", AP_URL, true);
  server.send(302, "text/plain", "");
  httpLog(302);
}

static void pinFormular(bool falsch);
static void seiteBewertung() {
  // Ansicht B „Auswertung“ offen: Portal-Fenster (ohne Adresszeile) zeigt direkt die Admin-Anmeldung
  if (ansicht == AUSWERTUNG) { pinFormular(false); return; }
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", SEITE_HTML);
  httpLog(200);
}

static void seiteSenden() {
  if (server.clientContentLength() > 32768) {  // Formular ist wenige KB groß. Hinweis: den Body hat der Core da schon gelesen, hier nur nicht auswerten
    htmlSenden(413, "Zu groß", "<p>Die Anfrage ist zu groß.</p>");
    return;
  }
  std::vector<std::string> werte;
  for (int i = 0; i < ANZAHL_FRAGEN; i++) werte.push_back(server.arg(FRAGEN[i].id).c_str());
  std::string fehler;
  if (!antwortPruefen(FRAGEN, ANZAHL_FRAGEN, werte, fehler)) {
    htmlSenden(400, "Bitte prüfen",
               "<h1>Da fehlt noch etwas</h1><p class='warn'>" + String(htmlEscape(fehler).c_str()) +
                   "</p><p><button onclick='history.back()'>Zurück zum Formular</button></p>");
    return;
  }
  int nr = stand.anzahl + 1;
  std::string zeile = csvZeile(nr, werte);
  // Sofort in den Flash: öffnen, anhängen, schließen (übersteht Stromausfall).
  // Vorher Platz prüfen (2 Blöcke Reserve für LittleFS-Verwaltung); halbe Zeilen wieder abschneiden.
  bool platz = LittleFS.totalBytes() - LittleFS.usedBytes() >= zeile.size() + 8192;
  File f = platz ? LittleFS.open(CSV_PFAD, FILE_APPEND) : File();
  size_t alt = f ? f.size() : 0;
  size_t w = f ? f.write((const uint8_t *)zeile.data(), zeile.size()) : 0;
  if (f) f.close();
  if (w != zeile.size()) {
    if (platz && w > 0) truncate((String("/littlefs") + CSV_PFAD).c_str(), alt);
    Serial.printf("[CSV] FEHLER beim Speichern%s\n", platz ? "" : " (Flash voll)");
    htmlSenden(500, "Fehler", "<h1>Hoppla</h1><p>Deine Antwort konnte nicht gespeichert werden. Bitte gib kurz der Kursleitung Bescheid.</p>");
    return;
  }
  std::vector<std::string> z;
  z.push_back(std::to_string(nr));
  z.insert(z.end(), werte.begin(), werte.end());
  statistikAufnehmen(stand, FRAGEN, ANZAHL_FRAGEN, z);
  Serial.printf("[CSV] Antwort #%d gespeichert (%u Bytes)\n", nr, (unsigned)zeile.size());

  // Gerät nach kurzer Zeit aus dem WLAN werfen und 10 min nicht wieder reinlassen
  // (pausiert, solange Ansicht B „Auswertung“ offen ist – Admin-Zugang mit dem eigenen Handy)
  uint8_t mac[6];
  if (ansicht != AUSWERTUNG && macZuIp(server.client().remoteIP(), mac)) {
    uint32_t jetzt = millis();
    portENTER_CRITICAL(&geraeteMux);
    eintragen(rauswurf, 12, mac, jetzt + RAUSWURF_NACH_MS);
    eintragen(gesperrt, 40, mac, jetzt);
    portEXIT_CRITICAL(&geraeteMux);
  }

  if (ansicht == START) zahlNeu = true;
  else neuZeichnen = true;
  feuerwerkStarten();

  htmlSenden(200, "Danke!",
             "<div class='karte' style='text-align:center;margin-top:40px'><div style='font-size:4rem'>&#127881;</div>"
             "<h1>Danke!</h1><p>Deine Bewertung ist angekommen.</p>"
             "<p><strong>Dein Gerät wird gleich automatisch vom Kurs-WLAN getrennt.</strong></p>"
             "<p style='color:#6b6b6b'>Du kannst das WLAN jetzt trennen.</p></div>"
             "<script>try{localStorage.setItem('kursbewertung_abgestimmt','1')}catch(e){}</script>");
}

// Raten bremsen ohne delay(): nach 5 Fehlversuchen 60 s lang jede PIN ablehnen (Loop läuft weiter)
static int pinFehler = 0;
static uint32_t pinSperreStart = 0;
static bool pinGesperrt() {
  if (pinFehler >= 5 && millis() - pinSperreStart >= 60000) pinFehler = 0;  // Sperre abgelaufen
  return pinFehler >= 5;
}

// Zufall aus der Hardware für std::shuffle (Admin-Freitexte, CSV-Export)
struct Zufall {
  using result_type = uint32_t;
  static constexpr uint32_t min() { return 0; }
  static constexpr uint32_t max() { return UINT32_MAX; }
  uint32_t operator()() { return esp_random(); }
};

static bool pinOk() {
  if (pinGesperrt()) return false;
  if (server.arg("pin") == ADMIN_PIN) { pinFehler = 0; return true; }
  if (server.hasArg("pin") && ++pinFehler >= 5) pinSperreStart = millis();
  return false;
}

static void pinFormular(bool falsch) {
  bool gesperrt = pinGesperrt();
  falsch = falsch || gesperrt;
  htmlSenden(falsch ? 403 : 200, "Admin",
             String("<h1>Auswertung</h1><div class='karte'>") +
                 (gesperrt ? "<p class='warn'>Zu viele Fehlversuche – bitte 1 Minute warten.</p>" : falsch ? "<p class='warn'>PIN falsch.</p>" : "") +
                 "<form method='post' action='/admin'><p><label>PIN: <input type='password' name='pin' inputmode='numeric' autofocus></label> "
                 "<button>Öffnen</button></p></form></div>");
}

// Admin-Gate: /admin, /export.csv, /loeschen nur in Ansicht B (jemand hat am Gerät „Auswertung“ getippt).
// In A und C: 302 auf die Startseite, die PIN wird gar nicht erst geprüft.
static bool adminGesperrt() {
  if (ansicht == AUSWERTUNG) return false;
  zumPortal();
  return true;
}

static void seiteAdmin() {
  if (adminGesperrt()) return;
  if (!pinOk()) { pinFormular(server.hasArg("pin")); return; }
  String pin = ADMIN_PIN;
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html; charset=utf-8",
              String("<!doctype html><html lang='de'><head><title>Auswertung</title>") + FPSTR(CSS) + "</head><body><main>");
  httpLog(200);
  String h = "<h1>Auswertung</h1><div class='karte'><form method='post' action='/export.csv'><input type='hidden' name='pin' value='" + pin +
             "'><button>CSV herunterladen</button></form>"
             // Ausweichweg fürs Android-Portal-Fenster (Downloads dort oft gesperrt)
             "<form method='post' action='/export.csv' style='margin-top:10px'><input type='hidden' name='pin' value='" + pin +
             "'><input type='hidden' name='als' value='text'><button>CSV als Text anzeigen</button></form>"
             "<p style='color:#6b6b6b'>Falls der Download nicht geht: „CSV als Text anzeigen“, dann lange drücken → Alles auswählen → Kopieren "
             "und z. B. in eine Notiz oder Mail an dich einfügen.</p>"
             "<p id='teilen' style='display:none'><button type='button'>CSV teilen</button></p></div>"
             // Teilen nur, wenn der Browser Dateien teilen kann (im Portal-Fenster meist nicht -> Knopf bleibt unsichtbar)
             "<script>(function(){var p=document.getElementById('teilen');try{var t=new File(['x'],'t.csv',{type:'text/csv'});"
             "if(!navigator.canShare||!navigator.canShare({files:[t]}))return;}catch(e){return;}p.style.display='block';"
             "p.firstChild.onclick=function(){var f=new FormData();f.append('pin','" + pin + "');"
             "fetch('/export.csv',{method:'POST',body:new URLSearchParams(f)}).then(function(r){return r.blob()}).then(function(b){"
             "return navigator.share({files:[new File([b],'kursbewertung.csv',{type:'text/csv'})]})}).catch(function(e){alert('Teilen ging nicht: '+e)})}})()</script>";
  if (!kopfPasst)
    h += "<p class='warn'>Achtung: Die Kopfzeile der CSV passt nicht zu den aktuellen Fragen (Fragen geändert?). "
         "CSV herunterladen und danach alle Antworten löschen.</p>";
  h += "<div class='karte'><p style='font-size:1.4rem'><strong>" + String(stand.anzahl) + "</strong> Antworten</p><table>";
  for (int i = 0; i < ANZAHL_FRAGEN; i++) {
    if (FRAGEN[i].typ != Typ::STERNE) continue;
    double m = mittel(stand, i);
    h += "<tr><td>" + String(htmlEscape(FRAGEN[i].text).c_str()) + "</td><td><strong>" +
         (m < 0 ? String("–") : String(zahlDeutsch(m, 2).c_str())) + "</strong></td><td>(" + stand.zahl[i] + ")</td></tr>";
  }
  h += "</table></div>";
  for (int i = 0; i < ANZAHL_FRAGEN; i++) {
    if (FRAGEN[i].typ != Typ::AUSWAHL) continue;
    h += "<div class='karte'><strong>" + String(htmlEscape(FRAGEN[i].text).c_str()) + "</strong><table>";
    for (int k = 0; k < FRAGEN[i].anzahlOptionen; k++)
      h += "<tr><td>" + String(htmlEscape(FRAGEN[i].optionen[k]).c_str()) + "</td><td>" + stand.optionZaehler[i][k] + "</td></tr>";
    h += "</table></div>";
  }
  server.sendContent(h);

  // Freitexte sammeln und in zufälliger Reihenfolge zeigen (Anonymität)
  std::vector<std::vector<std::string>> texte(ANZAHL_FRAGEN);
  csvLesen([&](int nr, const std::vector<std::string> &z) {
    if (nr == 0 || (int)z.size() < ANZAHL_FRAGEN + 1) return;
    for (int i = 0; i < ANZAHL_FRAGEN; i++)
      if (FRAGEN[i].typ == Typ::TEXT && !z[i + 1].empty() && texte[i].size() < 400) texte[i].push_back(z[i + 1]);
  });
  for (int i = 0; i < ANZAHL_FRAGEN; i++) {
    if (FRAGEN[i].typ != Typ::TEXT) continue;
    std::shuffle(texte[i].begin(), texte[i].end(), Zufall());
    server.sendContent("<div class='karte'><strong>" + String(htmlEscape(FRAGEN[i].text).c_str()) + "</strong> (" + texte[i].size() +
                       ", zufällige Reihenfolge)");
    for (auto &t : texte[i]) server.sendContent(String("<div class='text'>") + htmlEscape(ohneFormelschutz(t)).c_str() + "</div>");
    server.sendContent("</div>");
  }

  h = "<div class='karte'><form method='post' action='/export.csv'><input type='hidden' name='pin' value='" + pin +
      "'><button>CSV herunterladen</button></form></div>"
      "<div class='karte'><form method='post' action='/loeschen' onsubmit=\"return confirm('Wirklich ALLE Antworten löschen? Das lässt sich nicht rückgängig machen.')\">"
      "<input type='hidden' name='pin' value='" + pin + "'>"
      "<p><label><input type='checkbox' name='wirklich' value='ja' required> Ich will wirklich alle Antworten löschen</label></p>"
      "<button class='rot'>Alle Antworten löschen</button>"
      "<p style='color:#6b6b6b'>Danach musst du innerhalb von 15 s den BOOT-Knopf am Gerät drücken.</p></form></div>"
      "<p style='color:#6b6b6b'>Flash: " + String(LittleFS.usedBytes() / 1024) + " von " + String(LittleFS.totalBytes() / 1024) +
      " KB belegt</p></main></body></html>";
  server.sendContent(h);
  server.sendContent("");  // Ende der Übertragung
}

static void seiteExport() {
  if (adminGesperrt()) return;
  if (!pinOk()) { pinFormular(server.hasArg("pin")); return; }
  File f = LittleFS.open(CSV_PFAD, FILE_READ);
  if (!f) { htmlSenden(404, "Keine Daten", "<p>Noch keine CSV vorhanden.</p>"); return; }
  // Anonymität: Datenzeilen in zufälliger Reihenfolge, Nr neu durchgezählt (die Datei im Flash bleibt, wie sie ist).
  // 1. Durchgang: Anfang jeder Datenzeile merken (Zeilen können Zeilenumbrüche in "…" enthalten)
  std::vector<uint32_t> start;
  CsvLeser leser;
  uint8_t puf[256];
  uint32_t pos = 0, anfang = 0, kopfEnde = 0;
  bool kopf = true;
  int n;
  while ((n = f.read(puf, sizeof puf)) > 0)
    for (int i = 0; i < n; i++, pos++)
      if (leser.zeichen((char)puf[i])) {
        if (kopf) kopfEnde = pos + 1;
        else start.push_back(anfang);
        kopf = false;
        anfang = pos + 1;
      }
  if (leser.ende() && !kopf) start.push_back(anfang);
  std::shuffle(start.begin(), start.end(), Zufall());

  // als=text: Klartext im Browser (Android-Portal-Fenster kann oft nichts herunterladen)
  bool alsText = server.arg("als") == "text";
  if (!alsText) server.sendHeader("Content-Disposition", "attachment; filename=\"kursbewertung.csv\"");
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, alsText ? "text/plain; charset=utf-8" : "text/csv; charset=utf-8", "");
  httpLog(200);
  // Kopfzeile unverändert aus der Datei
  String block;
  f.seek(0);
  for (uint32_t rest = kopfEnde; rest > 0 && (n = f.read(puf, std::min<uint32_t>(rest, sizeof puf))) > 0; rest -= n) block.concat((const char *)puf, n);
  // 2. Durchgang: Zeilen in gemischter Reihenfolge, neu nummeriert
  int nr = 0;
  for (uint32_t s : start) {
    f.seek(s);
    CsvLeser z;
    bool fertig = false;
    while (!fertig && (n = f.read(puf, sizeof puf)) > 0)
      for (int i = 0; i < n && !fertig; i++) fertig = z.zeichen((char)puf[i]);
    if (!fertig && !z.ende()) continue;
    const auto &felder = z.felder();
    if (felder.size() < 2) continue;
    block += csvZeile(++nr, std::vector<std::string>(felder.begin() + 1, felder.end())).c_str();
    if (block.length() > 1024) { server.sendContent(block); block = ""; }
  }
  if (block.length()) server.sendContent(block);
  server.sendContent("");  // Ende der Übertragung
  f.close();
}

static void seiteLoeschen() {
  if (adminGesperrt()) return;
  if (!pinOk()) { pinFormular(server.hasArg("pin")); return; }
  if (server.arg("wirklich") != "ja") { htmlSenden(400, "Abgebrochen", "<p>Nicht bestätigt – nichts gelöscht.</p>"); return; }
  loeschWartet = true;
  loeschStart = millis();
  feuerwerkLaeuft = false;
  neuZeichnen = true;
  Serial.println("[ADMIN] Loeschen angefordert, warte auf BOOT-Knopf");
  htmlSenden(200, "Löschen bestätigen",
             "<h1>Jetzt am Gerät bestätigen</h1><div class='karte'><p>Drück <strong>innerhalb von 15 Sekunden</strong> "
             "den <strong>BOOT-Knopf</strong> am Gerät. Sonst wird nichts gelöscht.</p>"
             "<p><a class='knopf' href='/admin'>Zur Übersicht</a></p></div>");
}

// =============================================================================
// Eingaben: BOOT-Knopf und Touch
// =============================================================================
// A = START, B = AUSWERTUNG (Admin-Modus), C = SEITE. Nur B pausiert den Rauswurf und zeigt unter / die PIN.
static void ansichtSetzen(Ansicht neu) {
  bool warB = ansicht == AUSWERTUNG;
  ansicht = neu;
  neuZeichnen = true;
  if (warB == (neu == AUSWERTUNG)) return;  // Admin-Modus unverändert
  if (neu == AUSWERTUNG) {
    pinFehler = 0;  // PIN-Sperre beim Öffnen von B zurücksetzen (Zugriff nur mit Hand am Gerät)
    // Admin-Zugang: Rauswurf pausieren und Sperrliste leeren, damit das eigene Handy (hat evtl. selbst abgestimmt) wieder reinkommt
    portENTER_CRITICAL(&geraeteMux);
    for (auto &g : rauswurf) g.aktiv = false;
    for (auto &g : gesperrt) g.aktiv = false;
    portEXIT_CRITICAL(&geraeteMux);
    Serial.println("[WLAN] Ansicht Auswertung: Auto-Rauswurf pausiert, Sperrliste geleert");
  } else {
    Serial.println("[WLAN] Ansicht Start: Auto-Rauswurf wieder aktiv (fuer neue Abgaben)");
  }
}

static void knopfPruefen() {
  static bool stabil = HIGH, letzt = HIGH;
  static uint32_t wechsel = 0;
  bool roh = digitalRead(PIN_BOOT);
  uint32_t jetzt = millis();
  if (roh != letzt) { letzt = roh; wechsel = jetzt; }
  if (jetzt - wechsel > 30 && roh != stabil) {
    stabil = roh;
    if (stabil == LOW) {  // gedrückt
      if (loeschWartet) {
        loeschWartet = false;
        allesLoeschen();
        neuZeichnen = true;
      } else if (!feuerwerkLaeuft) {
        ansichtSetzen(ansicht == START ? AUSWERTUNG : START);  // BOOT: A <-> B, aus C zurück nach A
      }
    }
  }
}

// XPT2046 direkt auslesen (Protokoll wie paulstoffregen/XPT2046_Touchscreen, Rotation 1).
// Liefert false, wenn nicht (fest genug) gedrückt.
static int besteZwei(int a, int b, int c) {  // Mittel der zwei nächstliegenden Messungen
  int ab = abs(a - b), ac = abs(a - c), bc = abs(b - c);
  if (ab <= ac && ab <= bc) return (a + b) / 2;
  if (ac <= ab && ac <= bc) return (a + c) / 2;
  return (b + c) / 2;
}

static bool touchLesen(int &rx, int &ry, int &rz) {
  if (digitalRead(T_IRQ) == HIGH) return false;  // IRQ ist low, solange berührt
  int d[6];
  touchSpi.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(T_CS, LOW);
  touchSpi.transfer(0xB1);  // Z1
  int z1 = touchSpi.transfer16(0xC1) >> 3;  // Z2
  int z2 = touchSpi.transfer16(0x91) >> 3;  // X
  rz = z1 + 4095 - z2;
  touchSpi.transfer16(0x91);  // erste Messung ist verrauscht
  d[0] = touchSpi.transfer16(0xD1) >> 3;
  d[1] = touchSpi.transfer16(0x91) >> 3;
  d[2] = touchSpi.transfer16(0xD1) >> 3;
  d[3] = touchSpi.transfer16(0x91) >> 3;
  d[4] = touchSpi.transfer16(0xD0) >> 3;  // letzte Messung, danach Stromsparen mit IRQ an
  d[5] = touchSpi.transfer16(0) >> 3;
  digitalWrite(T_CS, HIGH);
  touchSpi.endTransaction();
  if (rz < 400) return false;  // zu leicht
  rx = besteZwei(d[0], d[2], d[4]);
  ry = besteZwei(d[1], d[3], d[5]);
  return true;
}

static void touchPruefen() {
  static uint32_t zuletzt = 0;
  int rx, ry, rz;
  if (!touchLesen(rx, ry, rz)) return;
  uint32_t jetzt = millis();
  bool neu = jetzt - zuletzt > 250;  // Entprellung: erst nach Loslassen wieder
  zuletzt = jetzt;
  if (!neu || loeschWartet || feuerwerkLaeuft) return;
  int x = constrain(map(rx, TOUCH_X_MIN, TOUCH_X_MAX, 0, BREITE - 1), 0, BREITE - 1);
  int y = constrain(map(ry, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, HOEHE - 1), 0, HOEHE - 1);
  if (TOUCH_X_SPIEGELN) x = BREITE - 1 - x;
  if (TOUCH_Y_SPIEGELN) y = HOEHE - 1 - y;
  bool zeile = y >= KN_Y - 25 && y <= KN_Y + KN_H + 10;  // großzügig
  bool rechts = zeile && x >= KA_X_R - 25;  // A: Auswertung, B/C: Zurück – alles Icon-Knöpfe an derselben Stelle
  bool links = zeile && ansicht == START && x <= KA_X_L + KA_W + 25;
  Serial.printf("[TOUCH] roh %d/%d z=%d -> %d/%d %s\n", rx, ry, rz, x, y, rechts ? "Knopf rechts" : links ? "Knopf links" : "");
  if (rechts) ansichtSetzen(ansicht == START ? AUSWERTUNG : START);  // A: Auswertung, B/C: Zurück
  else if (links) ansichtSetzen(SEITE);
}

// DHCP-Server: kurze Lease (Minuten), damit rausgeworfene Handys ihre Adresse schnell freigeben,
// und Adressbereich .2–.101 statt der .2–.12 des Cores. Der DHCP-Server (ESP-IDF 4.4) führt höchstens
// CONFIG_LWIP_DHCPS_MAX_STATION_NUM = 8 Einträge; darüber löscht er jede Sekunde den ältesten –
// auch den eines noch verbundenen Handys. Deshalb WLAN_MAX_CLIENTS = 8.
// Optionen lassen sich nur bei gestopptem DHCP-Server setzen.
static void dhcpEinstellen() {
  esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (!netif) { Serial.println("[DHCP] FEHLER: AP-Schnittstelle nicht gefunden"); return; }
  uint32_t lease = DHCP_LEASE_MIN;
  dhcps_lease_t bereich;
  bereich.enable = true;
  bereich.start_ip.addr = (uint32_t)IPAddress(AP_IP[0], AP_IP[1], AP_IP[2], 2);
  bereich.end_ip.addr = (uint32_t)IPAddress(AP_IP[0], AP_IP[1], AP_IP[2], 101);
  esp_err_t e1 = esp_netif_dhcps_stop(netif);
  esp_err_t e2 = esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &lease, sizeof lease);
  esp_err_t e3 = esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_REQUESTED_IP_ADDRESS, &bereich, sizeof bereich);
  esp_err_t e4 = esp_netif_dhcps_start(netif);
  // zur Kontrolle zurücklesen
  uint32_t leaseIst = 0;
  dhcps_lease_t bereichIst = {};
  esp_netif_dhcps_option(netif, ESP_NETIF_OP_GET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &leaseIst, sizeof leaseIst);
  esp_netif_dhcps_option(netif, ESP_NETIF_OP_GET, ESP_NETIF_REQUESTED_IP_ADDRESS, &bereichIst, sizeof bereichIst);
  Serial.printf("[DHCP] Lease %u min, Bereich %s - %s, max. %d Clients (stop %s, lease %s, bereich %s, start %s)\n", (unsigned)leaseIst,
                IPAddress(bereichIst.start_ip.addr).toString().c_str(), IPAddress(bereichIst.end_ip.addr).toString().c_str(), WLAN_MAX_CLIENTS,
                esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3), esp_err_to_name(e4));
}

// =============================================================================
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n[START] Kursbewertung");
  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, HIGH);
  pinMode(PIN_BOOT, INPUT_PULLUP);

  tft.init();
  tft.setRotation(ROTATION);
  tft.invertDisplay(INVERTIEREN);
  tft.fillScreen(TFT_BLACK);
  streifen.setColorDepth(16);
  feuerwerkMoeglich = streifen.createSprite(BREITE, STREIFEN_H) != nullptr;
  if (!feuerwerkMoeglich) Serial.println("[DISPLAY] Sprite-Speicher reicht nicht -> kein Feuerwerk");

  pinMode(T_CS, OUTPUT);
  digitalWrite(T_CS, HIGH);
  pinMode(T_IRQ, INPUT);
  touchSpi.begin(T_CLK, T_MISO, T_MOSI, T_CS);

  // Dateisystem (beim ersten Start formatieren)
  if (!LittleFS.begin(true)) {
    Serial.println("[FS] FEHLER: LittleFS nicht verfuegbar");
  } else {
    Serial.printf("[FS] LittleFS gemountet: %u von %u Bytes belegt\n", (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
    if (!LittleFS.exists(CSV_PFAD)) Serial.printf("[FS] %s neu angelegt: %s\n", CSV_PFAD, kopfSchreiben() ? "ok" : "FEHLER");
  }
  statistikLaden();
  Serial.printf("[CSV] %d Antworten geladen, Kopfzeile %s\n", stand.anzahl, kopfPasst ? "passt" : "PASST NICHT zu den Fragen");

  // WLAN-Zugangspunkt + Captive Portal
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
  bool apOk = WiFi.softAP(WLAN_SSID, WLAN_PASSWORT, WLAN_KANAL, 0, WLAN_MAX_CLIENTS);
  esp_err_t inaktiv = esp_wifi_set_inactive_time(WIFI_IF_AP, WLAN_INAKTIV_S);
  WiFi.onEvent(beiVerbindung, ARDUINO_EVENT_WIFI_AP_STACONNECTED);
  if (LOG_DIAG) {
    WiFi.onEvent(beiTrennung, ARDUINO_EVENT_WIFI_AP_STADISCONNECTED);
    WiFi.onEvent(beiIpVergabe, ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED);
  }
  Serial.printf("[AP] %s: SSID \"%s\" (%s), IP %s, Kanal %d, max. %d Clients, Inaktiv-Trennung %u s (%s)\n", apOk ? "gestartet" : "FEHLER",
                WLAN_SSID, WLAN_PASSWORT[0] ? "WPA2" : "offen", WiFi.softAPIP().toString().c_str(), WLAN_KANAL, WLAN_MAX_CLIENTS, WLAN_INAKTIV_S,
                inaktiv == ESP_OK ? "ok" : esp_err_to_name(inaktiv));
  dhcpEinstellen();
  dnsUdp.begin(53);

  server.on("/", HTTP_GET, seiteBewertung);
  server.on("/senden", HTTP_POST, seiteSenden);
  server.on("/ping", []() { server.send(204); httpLog(204); });
  server.on("/favicon.ico", []() { server.send(204); });  // sonst "[E] request handler not found" + 302 bei jedem Seitenaufruf
  server.on("/admin", seiteAdmin);
  server.on("/export.csv", seiteExport);
  server.on("/loeschen", HTTP_POST, seiteLoeschen);
  // Prüf-Adressen der Betriebssysteme -> Bewertungsseite (Captive Portal öffnet sich)
  for (const char *pfad : {"/generate_204", "/gen_204", "/hotspot-detect.html", "/library/test/success.html", "/connecttest.txt",
                           "/ncsi.txt", "/redirect", "/fwlink", "/canonical.html", "/success.txt"})
    server.on(pfad, zumPortal);
  server.onNotFound(zumPortal);
  server.begin();
  Serial.println("[WEB] Server laeuft auf Port 80");
  if (FEUERWERK_BEIM_START) feuerwerkStarten();  // Sichtprobe + Bildrate im Log, ohne abstimmen zu müssen
}

// Jede DNS-Anfrage -> AP_IP (Logik in kern.cpp, Host-getestet)
static void dnsBearbeiten() {
  static uint8_t anfrage[512], antwort[512];
  static const uint8_t *ip = AP_IP_BYTES;
  static const String ipText = AP_IP.toString();
  for (int i = 0; i < 4 && dnsUdp.parsePacket() > 0; i++) {
    int len = dnsUdp.read(anfrage, sizeof anfrage);
    size_t n = len > 0 ? dnsAntwort(anfrage, len, antwort, sizeof antwort, ip) : 0;
    if (LOG_DIAG) {
      std::string name;
      uint16_t typ = 0;
      bool lesbar = len > 0 && dnsFrageLesen(anfrage, len, name, typ);
      Serial.printf("[DNS] %s %s -> %s\n", lesbar ? name.c_str() : "(unlesbar)", dnsTypName(typ).c_str(),
                    !n ? "keine Antwort" : antwort[7] ? ipText.c_str() : "leer (NOERROR)");
    }
    if (!n) continue;
    dnsUdp.beginPacket(dnsUdp.remoteIP(), dnsUdp.remotePort());
    dnsUdp.write(antwort, n);
    dnsUdp.endPacket();
  }
}

void loop() {
  dnsBearbeiten();
  server.handleClient();
  rauswurfBearbeiten();
  knopfPruefen();
  touchPruefen();

  uint32_t jetzt = millis();
  if (loeschWartet) {
    uint32_t vergangen = jetzt - loeschStart;
    if (vergangen >= LOESCH_FENSTER_MS) {
      loeschWartet = false;
      neuZeichnen = true;
      Serial.println("[ADMIN] Loeschen abgelaufen, nichts geloescht");
    } else {
      loeschHinweisZeichnen((LOESCH_FENSTER_MS - vergangen + 999) / 1000);
      return;
    }
  }

  if (feuerwerkLaeuft) {
    float t = (jetzt - feuerwerkStart) / 1000.0f;
    if (t >= FEUERWERK_DAUER) {
      feuerwerkLaeuft = false;
      neuZeichnen = true;
      uint32_t dauer = jetzt - feuerwerkStart;
      Serial.printf("[FEUERWERK] %u Bilder in %u ms = %.1f Bilder/s, laengstes Bild %u ms\n", (unsigned)feuerwerkBilder, (unsigned)dauer,
                    feuerwerkBilder * 1000.0f / dauer, (unsigned)(feuerwerkMaxUs / 1000));
    } else if (jetzt - feuerwerkBild >= 30) {  // höchstens ~33 Bilder/s, Server läuft zwischendurch weiter
      feuerwerkBild = jetzt;
      uint32_t t0 = micros();
      feuerwerkFrame(t);
      feuerwerkMaxUs = std::max(feuerwerkMaxUs, (uint32_t)(micros() - t0));
      feuerwerkBilder++;
    }
    return;
  }

  if (neuZeichnen) {
    neuZeichnen = zahlNeu = false;
    uint32_t t0 = millis();
    if (ansicht == START) startZeichnen();
    else if (ansicht == SEITE) seiteQrZeichnen();
    else auswertungZeichnen();
    Serial.printf("[DISPLAY] Ansicht %s aufgebaut in %u ms\n", ansicht == START ? "A" : ansicht == SEITE ? "C" : "B",
                  (unsigned)(millis() - t0));
  } else if (zahlNeu) {
    zahlNeu = false;
    zahlStartZeichnen();
  }
}
