// Einstellungen des Bewertungsgeräts. Fragen stehen NICHT hier, sondern in web/fragen.json.
//
// VORLAGE: Diese Datei nach src/konfig.h kopieren und dort anpassen (mindestens ADMIN_PIN).
//   cp src/konfig.beispiel.h src/konfig.h
// src/konfig.h steht in .gitignore und landet so nie im Repository.
#pragma once
#include <stdint.h>

// ---- WLAN ------------------------------------------------------------------
static const char *const WLAN_SSID = "Kursbewertung";  // Name des eigenen WLANs (steht auch im QR-Code)
// Leer = OFFENES WLAN (so gedacht: Daten anonym, Admin per PIN, Reichweite = ein Raum).
// Restrisiko: Fremde in Reichweite könnten abstimmen. Für WPA2 hier ein Passwort (min. 8 Zeichen)
// eintragen, z. B. "DEIN_WLAN_PASSWORT"; der WLAN-QR-Code enthält es dann automatisch.
static const char *const WLAN_PASSWORT = "";
static const int WLAN_KANAL = 6;
// Adresse des Geräts im eigenen WLAN (Netz /24, DHCP vergibt .2–.101). Bewusst KEIN privater Bereich
// (192.168.x/10.x/172.16–31.x): Android verwirft vermutlich DNS-Antworten mit privater IP für seine
// Prüf-Adressen und öffnet dann das Portal nicht (beobachtet an einem Android-Handy). 4.3.2.1 wie bei anderen ESP32-Portalen.
static const uint8_t AP_IP_BYTES[4] = {4, 3, 2, 1};
static const int WLAN_MAX_CLIENTS = 8;           // = Pool des DHCP-Servers (CONFIG_LWIP_DHCPS_MAX_STATION_NUM 8)
static const uint32_t DHCP_LEASE_MIN = 2;        // kurze Lease: rausgeworfene Handys geben die Adresse schnell frei
// Inaktive Handys nach x s trennen (min. 10). 300 = IDF-Standard. Vorher 30: Handys im Stromsparmodus flogen raus,
// solange der Anmeldehinweis noch lag bzw. beim langsamen Ausfüllen. Plätze macht der Auto-Rauswurf frei.
static const uint16_t WLAN_INAKTIV_S = 300;
static const uint32_t RAUSWURF_NACH_MS = 8000;   // nach Abgabe: so lange darf die Danke-Seite laden
static const uint32_t SPERRE_MS = 10UL * 60 * 1000;  // abgestimmte Geräte so lange nicht wieder reinlassen (nur RAM)

// ---- Admin -------------------------------------------------------------------
static const char *const ADMIN_PIN = "DEINE_PIN";  // UNBEDINGT ändern, nur Ziffern (das Eingabefeld zeigt eine Zifferntastatur)
static const uint32_t LOESCH_FENSTER_MS = 15000;  // BOOT-Knopf-Bestätigung nach Web-Bestätigung

// ---- Display -------------------------------------------------------------------
// Querformat: 1 oder 3 (3 = um 180° gedreht). Touch-Mapping unten passt zu 1.
static const uint8_t ROTATION = 1;
static const bool INVERTIEREN = false;  // Farben negativ? -> true
static const bool FEUERWERK = true;     // Feuerwerk (ca. 5 s, Vollbild) bei jeder neuen Abgabe
static const bool FEUERWERK_BEIM_START = true;  // einmal nach dem Einschalten (Sichtprobe ohne Abstimmen)

// ---- Diagnose ------------------------------------------------------------------
// [DNS]/[HTTP]/[WLAN]-Zeilen im Serial-Log (nur Serial, nichts in den Flash, keine MAC). Handy-IPs
// (4.3.2.x) erscheinen nur in [DHCP]-Zeilen des Serial-Logs, nie im Flash oder in der CSV.
static const bool LOG_DIAG = true;

// ---- Touch (XPT2046, eigener SPI-Bus) ------------------------------------------
// Rohwerte grob auf 320x240 abbilden (gängige CYD-Werte). Liegt der Druckpunkt
// daneben: Serial-Monitor zeigt "[TOUCH] roh x/y -> x/y", Werte hier anpassen.
static const int TOUCH_X_MIN = 200, TOUCH_X_MAX = 3700;
static const int TOUCH_Y_MIN = 240, TOUCH_Y_MAX = 3800;
static const bool TOUCH_X_SPIEGELN = false;  // bei ROTATION 3 beide auf true
static const bool TOUCH_Y_SPIEGELN = false;
