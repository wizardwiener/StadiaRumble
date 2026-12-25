# Stadia Rumble (`v1.2.6`)

[![Version](https://img.shields.io/badge/version-v1.2.6-FF5238?style=flat-square)](https://github.com/wizardwiener/StadiaRumble/releases)
[![Plattform](https://img.shields.io/badge/plattform-Windows%2010%2F11%20x64-0078D4?style=flat-square)](https://github.com/wizardwiener/StadiaRumble)
[![Verbindung](https://img.shields.io/badge/interface-Bluetooth%20LE%20%7C%20USB-0082FC?style=flat-square)](https://github.com/wizardwiener/StadiaRumble)
[![Lizenz: GPL-3.0](https://img.shields.io/badge/lizenz-GPL--3.0-2EA44F?style=flat-square)](./LICENSE)

> **Sprache:** [English](./README.md) | [Українська](./README.uk.md) | Deutsch | [Русский](./README.ru.md)

![Stadia Rumble Studio — Controller-Tab](docs/controller-tab-de-v126.png)

Windows 10/11 x64 **UMDF2-HID-Minitreiber** und begleitendes Kontrollstudio (**Stadia Rumble Studio**) für den **Google Stadia Controller** über **Bluetooth LE** und **USB**. Bindet den Controller in Spielen als regulären **Xbox Wireless Controller (XInput)** ein – mit vollständiger Dual-Motor-Vibration, SEH-gehärtetem BLE-GATT-Transport, persistenten Treiberprofilen (`0xE2`), autonomen Treibermakros (`0xE3`) und Echtzeit-BLE/Rumble-Telemetrie (`0xE1`).

*Unabhängiges Open-Source-Projekt ohne Verbindung zu Google oder Microsoft. Der Treiberkern (`driver/`) basiert auf [`aisk/WinStadia`](https://github.com/aisk/WinStadia) unter GNU **GPL-3.0** — siehe [`LICENSE`](./LICENSE), [`THIRD_PARTY_NOTICES.md`](./THIRD_PARTY_NOTICES.md) und [`UPSTREAM_REVISION.txt`](./UPSTREAM_REVISION.txt).*

---

## Neuheiten in `v1.2.6`

- **SEH- & `VirtualQuery`-GATT-Härtung (`driver/private-gatt.cpp`):** Prüft COM-Objekt- und Vtable-Zeiger vor jedem Aufruf via `VirtualQuery` (Lese-/Ausführungsrechte) und kapselt dynamische `bthserv`-WinRT-Aufrufe in `__try / __except`-SEH-Blöcken (`0xE1[46]`), um `WUDFHost.exe`-Abstürze bei Windows-Updates zu verhindern.
- **Dynamische OS-Build-Erkennung & Registry-Overrides:** Nutzt `RtlGetVersion` (Windows 10/11 Builds `19041–26300+`) und liest optionale Slot-Overrides aus `HKLM\SYSTEM\CurrentControlSet\Services\winstadia\Parameters\GattSlots` (`advapi32.lib`) ohne Neukompilierung.
- **Sauberes Surprise Removal (`driver/stadia.c`):** Bricht Timer und Rumble-Worker-Threads bei abruptem USB- oder Bluetooth-Abbruch sofort ab und gibt gehaltene Makro-/Media-Tasten sauber frei.
- **Gehärtete lokale Web-Bridge & Studio-UX (`app/StadiaRumbleApp.cs`):** Erzwingt strikte `Host`- (`127.0.0.1:<port>`) und `X-Stadia-Token`-Validierung, bietet den integrierten **Browser**-Wähler (`ChromiumBrowserCatalog`) und UTF-8-Kompilierung (`/codepage:65001`).
- **Flexible Windows-10-Tray- & Autostart-Optionen:** Sofortiger Autostart per **Aufgabenplanung (`AtLogOn`, 0 s)** statt verzögertem `HKCU\...\Run`, konfigurierbare Startverzögerung (`0–60 s` / `0–120 s`), Benachrichtigungsmodi (*Nur beim ersten Mal* / *Aus* / *Bei jeder Verbindung*), Option **Tray-Symbol immer anzeigen**, leichterer Hintergrundmodus `--win10-tray`, Schnellmenü im Tray und Caching statischer Studio-Dateien.
- **Sanftes, hochauflösendes Couch-Maus-Scrolling & Seitentasten (`X` / `Y`):** Ersetzt grobe `120`-Einheiten-Sprünge durch feine `WHEEL_DELTA`-Sub-Schritte (`dt`-skalierte quadratische Kurve, EMA-Glättung, feiner `L2`-Präzisionsmodus und Reset bei Richtungswechsel unter Windows 10; verbesserte Kurve in `driver/stadia.c` unter Windows 11). Fügt außerdem **Maus Zurück (`X` / Mouse 4 / `XButton1`)** und **Maus Vorwärts (`Y` / Mouse 5 / `XButton2`)** hinzu — unter Windows 10 frei belegbar (`0` = aus, `1–14` = beliebige Taste) via `SendInput` und unter Windows 11 nativ im 5-Tasten-HID-Mausbericht `0x07` (`X`/`Y` mit Kollisionsschutz).
- **GitHub Actions Release-Workflow (`.github/workflows/release.yml`):** Automatisierte Paketierung von `StadiaRumble-v1.2.6-win-x64.zip`.

---

## Gemessene Stabilität & Benchmarks

Auf realer Hardware unter **Windows 10/11 x64 (24H2 / 26H2, bis Build 26300+)** über Bluetooth LE verifiziert:

| Metrik | Gemessenes Ergebnis |
| :--- | :--- |
| **BLE-Eingabeintervall** | `7,5 ms` (~133 Hz bei kontinuierlicher Bewegung) |
| **BLE-Rumble-ACK-Latenz** | `11–16 ms` (`WriteLatencyMs`) |
| **GATT-SEH-Schutzstatus (`0xE1[46]`)** | `0x00` (`OK`, `0` `RumbleFailures`) |
| **Treiber- / GATT-Fehlercodes** | `0x00000000` (`DriverError` & `RumbleError`) |
| **Akku-Telemetrie** | Echtzeit-Prozentwerte über Windows BLE GATT (`0x180F`) + `0xE1` |

---

## Funktionen

### 1. UMDF2-HID-Minitreiber (`driver/`)
- **Bluetooth LE & USB:** Bindet den Stadia Controller nahtlos als **Xbox Wireless Controller** (`VID_045E / PID_02FD`) über `xinputhid` ein – ohne Systemdateien zu verändern oder Test-Signing zu aktivieren.
- **Dedizierter Rumble-Thread mit Coalescing:** Trennt `IOCTL_HID_READ_REPORT`-Eingabewarteschlangen strikt von BLE-GATT-Schreibvorgängen (`bthserv`). Sofortige Priorität für Motor-Stopp `(0, 0)`.
- **HID Feature Report `0xE1` (Telemetrie):** Liefert Verbindungstyp, Motorauslastung, Schreib-/Fehlerzähler, BLE-ACK-Latenz (`ms`), `NTSTATUS`-Fehlercodes, GATT-SEH-Byte (`0xE1[46]`), Turbo-Status und den rohen HID-Bericht.
- **HID Feature Report `0xE2` (Treiberprofil in der Registry):**
  - Verstärkung für linken (`Strong`) und rechten (`Weak`) Motor (`0–100%`)
  - Stick- (`0–25%`) und Trigger-Deadzone (`0–20%`), Hair-Trigger-Schwelle (`50–100%`)
  - Stick-Tausch (`Swap LS ↔ RS`) und Achseninvertierung (`LY` / `RY`)
  - BLE-Timing-Parameter (`IntervalMs`, `PostAckGapMs`, `MinDelta`)
  - **Hardware-Turbo (`Assistant + Taste`):** Treiberinterner `WdfTimer` (`5–25 Hz`, **Toggle** oder **Hold**) für `A/B/X/Y/L1/R1/L2/R2/LS/RS`
- **HID Feature Report `0xE3` + native Keyboard- (`0x05`), Consumer- (`0x06`) & Mouse-Collections (`0x07`):**
  - `Assistant`, `Capture`, `Assistant + D-Pad` (Lautstärke +/– und Titel vor/zurück mit D-Pad-Unterdrückung im Spiel), benutzerdefinierte Tastenkombinationen sowie der **Couch-Maus-Modus** laufen unter Windows 11 direkt im Treiber und bleiben in `StadiaMacroSettings` erhalten.
  - **Couch-Maus-Modus:** Per frei wählbarer Tastenkombination umschaltbar (Standard **`View + Menu`**, Sofort / `0,4s` / `0,8s` Halten). Linker Stick bewegt den Mauszeiger, rechter Stick scrollt vertikal/horizontal, D-Pad sendet Pfeiltasten; Linksklick (`A`), Rechtsklick (`B`), Mittelklick (`R3` oder `R1`/beliebige Taste), Zurück / Mouse 4 (`X`), Vorwärts / Mouse 5 (`Y`), Präzisionsbremse (`L2`), Tempo (`20–200%`), Stick-Tausch, Scroll-Invertierung und XInput-Unterdrückung sind frei anpassbar. Die Seitentasten (`XButton1`/`XButton2`) sind unter Windows 10 frei belegbar (`SendInput`) und unter Windows 11 nativ als 5-Tasten-HID-Maus (`0x07`, gleicher 6-Byte-Bericht, Standard `X`/`Y` mit Kollisionsschutz) verfügbar. Enthält **Schnell-Schließen (`Alt + F4`, Standard `L1 + L3 + R3`, anpassbar)** mit **Sicherheitssperre**: Bei deaktiviertem Maus-Modus bleibt `Alt + F4` komplett gesperrt.

### 2. Stadia Rumble Studio (`app/` + `app/web/`)
- **60-Hz-Web-Studio-Oberfläche:** `StadiaRumble.bat` (oder `StadiaRumble.exe`) startet eine abgesicherte lokale `127.0.0.1`-Treiberbrücke in einem isolierten Chromium-Fenster mit **Browser**-Auswahl und klassischem `--classic`-WinForms-Fallback.
- **6 Studio-Tabs:** *Gamepad* (60-Hz-Live-Monitor, **Auto / #1–#4**-XInput-Slotwahl & Motortest), *BLE-Monitor* (Latenz, RSSI, Schreib-/Fehlergraphen), *Energie* (`0xE1` + Windows BLE Battery), *Makros & Turbo* (autonome `0xE3`-Makros, **Couch-Maus-Konfigurator**, Tastenerfassung & Hardware-Turbo `5–25 Hz`), *WebHID / `0xE2`* (alle Regler + `.bin`/`.reg`-Export) und *Dump-Analyzer* (Windows-WUDF/`bthserv`-Scanner & `.txt`-Log-Auswertung).
- **Windows 11 Standalone / Windows 10 Auto-Tray:** Unter **Windows 11** gibt es weder Autostart noch Tray-Symbol – nach dem Schließen `[X]` laufen Makros (`0xE3`), Couch-Maus (`0x07` + geschütztes `Alt + F4`) und Turbo (`0xE2`) vollständig autonom in `winstadia.dll`. Unter **Windows 10** (`C:\StadiaRumble\`) übernimmt die automatische Tray-Brücke Makros und Couch-Maus per `SendInput`.
- **4 UI-Sprachen (`УКР / ENG / DEU / РУС`)** und **Zero-SDK-Build** über das integrierte Windows `.NET Framework 4.x` (`csc.exe`).

---

## Voraussetzungen

- **OS:** Windows 10 2004–22H2 **x64** (Build `19041–19045`, **Bluetooth LE**) oder Windows 11 **x64** / Server 2025 (Build `22000+`, **USB + Bluetooth LE**; getestet bis **26300+**).
- **Controller:** Google Stadia Controller im **Bluetooth-LE-Modus** oder per USB-C verbunden.
- **Rechte:** Administratorrechte (UAC) sind nur für Installation oder Deinstallation des Treibers nötig.
- **Abhängigkeiten:** **Keine Vorinstallation erforderlich.** `driver/build.ps1` lädt bei Bedarf portables MSVC + Windows SDK + WDK von Microsoft automatisch herunter und `install.bat` räumt temporäre Dateien anschließend wieder auf.

---

## Schnellstart (Endanwender)

1. Laden Sie das aktuelle Archiv (`StadiaRumble-v1.2.6-win-x64.zip`) von [**GitHub Releases**](https://github.com/wizardwiener/StadiaRumble/releases) herunter und entpacken Sie es.
2. Rechtsklick auf **`install.bat`** (oder **`manage.bat`**) → **Als Administrator ausführen**.
   - Erstellt bei Bedarf `winstadia.dll`, signiert das Treiberpaket mit einem lokalen Einmal-Zertifikat (dessen privater Schlüssel sofort gelöscht wird), installiert den Treiber per `pnputil` und kompiliert `StadiaRumble.exe`.
3. Verbinden Sie Ihren **Google Stadia Controller** via Bluetooth LE oder USB.
   - **Bereits vor der Installation gekoppelt?** Falls sich der Controller nicht erneut verbindet oder weiterhin `hidbthle.inf` (`ConfigFlags=32`) nutzt, entfernen Sie das Stadia-Gerät unter **Einstellungen → Bluetooth & Geräte**, halten Sie **Y + Stadia** bis zum orangenen Blinken gedrückt und koppeln Sie ihn über **Gerät hinzufügen → Bluetooth** neu. Prüfen Sie vor dem Test, ob **Stadia controller (Stadia Rumble)** aktiv ist.
4. Starten Sie **`StadiaRumble.bat`**, testen Sie die Vibration, prüfen Sie BLE/Akku-Werte und speichern Sie `0xE2` / `0xE3` im Treiber – danach kann das Fenster einfach per `[X]` geschlossen werden.

Zum vollständigen Entfernen des Treibers führen Sie **`uninstall.bat`** als Administrator aus (oder `.\driver\install.ps1 -Uninstall`).

---

## Aus dem Quellcode bauen (Entwickler)

```powershell
git clone https://github.com/wizardwiener/StadiaRumble.git
cd StadiaRumble

# 1. UMDF2-Treiberpaket bauen (Ausgabe in driver\out\pkg)
Set-ExecutionPolicy -Scope Process Bypass
.\driver\build.ps1

# 2. Treiber installieren (UAC-Abfrage)
.\driver\install.ps1

# 3. Treiberstatus in der Konsole prüfen
.\driver\status.ps1

# 4. Stadia Rumble Studio bauen & starten
.\StadiaRumble.bat
```

---

## Architektur & Fehlerbehebung

- **Controller war bereits vor der Installation per Bluetooth gekoppelt (`hidbthle.inf` / `ConfigFlags=32`):** Auch bei `pnputil` Exit-Code `0` kann Windows die alte HID-Bindung beibehalten. Entfernen Sie den Stadia-Controller unter **Einstellungen → Bluetooth & Geräte**, halten Sie **Y + Stadia** bis zum orangenen Blinken gedrückt, koppeln Sie ihn via **Gerät hinzufügen → Bluetooth** neu und prüfen Sie, dass **Stadia controller (Stadia Rumble)** aktiv ist.

- **Controller verbindet sich nach Windows-Neustart nicht oder trennt sich im Sekundentakt (`BTHUSB`-Fehler, besonders auf Laptops):** Funktioniert der Controller an einem externen USB-Bluetooth-Stick stabil, bricht aber über das interne Modul alle ~50 ms ab, finden sich im Windows-Ereignisprotokoll `System` häufig `[BTHUSB]`-Fehler (*HCI-Ereignisgröße stimmt nicht überein* oder *Zeitüberschreitung beim Adapterbefehl*). Führen Sie einen sauberen Reset des Bluetooth-Stacks durch:
  1. Laden Sie vorab den neuesten Bluetooth-Treiber direkt beim Laptop- oder Mainboard-Hersteller herunter (Dell, ASUS, Intel, Realtek usw.).
  2. Starten Sie **`clean-uninstall.bat`** als Administrator (oder `driver\clean-uninstall.ps1`), um alte `winstadia`-Pakete restlos zu entfernen.
  3. Öffnen Sie den **Geräte-Manager** → **Ansicht → Ausgeblendete Geräte anzeigen** → **Bluetooth**. Rechtsklick auf den Haupt-Bluetooth-Adapter → **Gerät deinstallieren** und unbedingt **„Versuchen, den Treiber für dieses Gerät zu entfernen“** aktivieren. Entfernen Sie außerdem ausgegraute Stadia-Reste/Duplikate unter **Bluetooth**, **Eingabegeräte (HID)** und **USB-Controller**.
  4. **PC neu starten**, den heruntergeladenen Hersteller-Treiber installieren und unter *Eigenschaften des Adapters → Energieverwaltung* die Option **„Computer kann das Gerät ausschalten, um Energie zu sparen“** deaktivieren (optional auch den **Schnellstart / Fast Startup** in den Energieoptionen deaktivieren).
  5. **Controller zurücksetzen:** Stadia Controller einschalten und **Assistant + Capture** gleichzeitig **6 Sekunden** gedrückt halten, bis er vibriert und blinkt. Alte Kopplung in **Einstellungen → Bluetooth & Geräte** entfernen, **Stadia + Y** bis zum orangenen Blinken halten und neu koppeln.
  6. Rechtsklick auf **`install.bat`** → **Als Administrator ausführen**, um `StadiaRumble` sauber zu installieren. *(Tipp: Akku möglichst über ~30–40 % halten, da sehr niedriger Akkustand BLE-Timeouts und Vibrationsfehler begünstigt.)*

- **Internes WinRT-GATT-Interface (`private-gatt.cpp`):** Der Standardtreiber `HidOverGatt` unter Windows lehnt BLE-Ausgabeberichte (`0xC0070057`) ab. `winstadia.dll` kommuniziert daher direkt über `GattClientDevice` mit `bthserv` – abgesichert durch `VirtualQuery`, SEH (`__try/__except`), Build-Erkennung und `GattSlots`-Registry-Overrides.
- **Controller nicht sichtbar / `0xE2` oder `0xE3` nicht verfügbar:** Starten Sie `install.bat` erneut als Administrator, um `winstadia.dll` im Driver Store zu aktualisieren, oder prüfen Sie `.\driver\status.ps1`.
- **Keine Vibration in Spielen:** Stellen Sie sicher, dass `Strong/Weak %` > `0%` gesetzt sind, `0xE1[46]` `0x00 (OK)` zeigt und die Vibration im Spiel aktiviert ist.
- **Doppeleingaben in Steam-Menüs:** Deaktivieren Sie den **Xbox-Treiber für erweiterte Features** unter **Steam → Einstellungen → Controller**.
- **Saubere Deinstallation & vollständiger Reset:** Starten Sie **`clean-uninstall.bat`** (UAC wird automatisch angefordert) – beendet StadiaRumble, entfernt alte `xinputhid`-Filter, alle `oem*.inf`-Pakete (`winstadia.dll`) sowie alte Build-Caches und stellt den Windows-Standard-HID-Treiber wieder her; führen Sie danach **`install.bat`** als Administrator aus, um sauber neu zu bauen und zu installieren. Für eine einfache Deinstallation steht weiterhin **`uninstall.bat`** bereit.
- **Makros unter Windows 10 vs. Windows 11 (Umschalter in „Makros & Turbo“):** Unter **Windows 11** (`22000+`) stellt `winstadia.dll` native HID Keyboard- (`0x05`) und Consumer- (`0x06`) Collections autonom bereit – **kein Tray-Symbol, kein Autostart und kein Hintergrundprozess** (funktioniert auch nach `[X]`). Unter **Windows 10** (`19041–19045`) nutzt der Treiber nur den reinen Gamepad-Deskriptor (`HidDescriptorWin10`), um Code-10-Fehler zu vermeiden. Für Makros unter Windows 10 **das Archiv nach `C:\StadiaRumble\` entpacken und den Ordner nicht löschen**: Der **Windows 10-Modus** richtet standardmäßig einen sofortigen **Aufgabenplanungs-Eintrag (`AtLogOn`)** (`StadiaRumbleWin10Bridge`, umschaltbar auf `HKCU\...\Run` oder deaktiviert) mit wählbarer Verzögerung, Benachrichtigungsmodus (*Nur beim ersten Mal* / *Aus* / *Bei jeder Verbindung*) und optional dauerhaft sichtbarem Tray-Symbol ein – sowohl in Studio als auch direkt im Rechtsklick-Menü des Tray-Symbols. Beim Umschalten auf **Windows 11** oder über `clean-uninstall.bat` wird die Aufgabe sauber entfernt. Hardware-Turbo (`0xE2`) läuft unter beiden Systemen direkt im Treiber.
- **Motorstärke & Deskriptor:** Beide Regler sind auf **0–100%** begrenzt (UI, API, `0xE2`). **HID/USB-Deskriptor prüfen** nutzt zuerst **WebHID** (mit WebUSB-Fallback), da Windows HID-Controller vor WebUSB verbirgt.
- **Integrität & Tests:** Jedes Archiv enthält **`SHA256SUMS.txt`** und **`.\verify-integrity.ps1`**. Siehe [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) und `npm test`.

