# Valora – Firmware

Smarter 4-Duft-Diffusor („Philips Hue für Düfte“) auf Basis ESP32-S3.

- `firmware/valora/` – Arduino-Sketch (ESP32-S3, Arduino-ESP32 3.3.13)
- `app/index.html` – Web-App, die der ESP unter http://valora.local ausliefert
- `tools/make_header.py` – erzeugt `firmware/valora/app_html.h` aus der App

## Updates

Bei jedem Push mit neuer `FW_VERSION` in `firmware/valora/config.h` baut GitHub Actions die Firmware
und veröffentlicht `firmware.bin` + `version.json` als Release. Die Valora prüft alle 6 Stunden
(oder per „Nach Updates suchen“ in der App) und installiert erst nach Bestätigung in der App.

### Von Claude zurück zur Codex-App 0.7.3

Wähle in der Claude-App unter **Gerät → Firmware & Updates → Variante** den Eintrag
**Codex**. Tippe auf **Nach Updates suchen**, prüfe die Versionsnummer 0.7.3 und
bestätige **Jetzt installieren**. Lade nach dem Neustart http://valora.local neu.
Der Download unter `codex-latest` ist ein einmaliger Einstieg für die Claude-Firmware
0.7.x. Er enthält dieselben Dateien wie `v0.7.3` und bleibt auf diesem Stand.
Die Codex-App prüft anschließend wieder den regulären GitHub-Download `releases/latest`.

### WLAN und Duftplätze

Der Schriftzug blinkt während der WLAN-Suche blau und leuchtet ohne Verbindung rot.
Sobald Valora verbunden ist, leuchtet er einmal fünf Sekunden grün. Diese Hinweise
erscheinen auch bei ausgeschaltetem Gerät oder Schriftzug, solange Valora Strom hat.
Anschließend gilt wieder die eingestellte Logo-Helligkeit oder das Logo bleibt aus.

Mit **Lichtstil → Duftplätze** leuchten bei jedem Nebelstoß die zugeordneten Halo-LEDs
in der Farbe der aktiven Kartusche. In den Pausen bleibt der Halo dunkel. Zum
Ausrichten wähle **Nur Licht** und dann **Lichtstil → Duftplätze → LEDs zuordnen**.
Tippe auf einen Platz und wähle eine oder mehrere Nummern aus. **Prüfen** lässt die
Auswahl zwei Sekunden aufleuchten, ohne den Vernebler zu starten. Erst **Speichern**
übernimmt die Gruppe auf dem Gerät. Die Zählung beginnt bei 0 und hängt vom
Startpunkt und der Laufrichtung ab.

Die Voreinstellung für Platz 1 ist **17 und 18**, für die weiteren Plätze jeweils
24, 30 und 36. Eigene Einzelpositionen der Claude-Version bleiben beim Wechsel
erhalten. Bei Position 18 für Platz 1 kommt die 17 hinzu. Die Zuordnung lässt sich
für jeden Platz frei ändern, auch auf nicht benachbarte LEDs.

Die API verwendet `ledfx=16` und `ledgroup1` bis `ledgroup4` mit einer Liste von
Nummern, etwa `ledgroup1=17,18`. Der Status enthält `led.groups`. Eine Vorschau
mit `ledcheck=0:17,18` für den ersten Platz ändert die Zuordnung nicht.

## Die neue App ab Version 0.6.0

Öffne nach dem Update http://valora.local im selben WLAN. Auf dem iPhone kannst du die App
in Safari mit „Teilen → Zum Home-Bildschirm“ ablegen. Im Setup-WLAN erscheint zuerst
die WLAN-Einrichtung. Die App läuft ohne externe Ressourcen, auch ohne Internet.

### Licht ohne Duft ab 0.6.1

Tippe bei ausgeschaltetem Gerät im Raum auf **Nur Licht**. Die App sendet in einer
Anfrage zuerst die Duftsperre, dann Halo, Schriftzug und zuletzt den Einschaltbefehl.
**Nur Duft** startet nach Bestätigung ohne Licht. Im laufenden Betrieb schaltest du
Duft und Licht unabhängig. Der Lichtschalter steuert Halo und Schriftzug zusammen.
Unter **Lichtstil** kannst du beide einzeln einstellen. Die Duftsperre hat Vorrang
vor Szenen und Boost. Ein ausdrücklich gestarteter Solo-Test kann die Sperre umgehen.

Unter **Gerät → Einschaltverhalten** stehen drei Möglichkeiten zur Wahl.

- **Letzter Stand** übernimmt die am Gerät eingestellten Schalter. Das ist die Voreinstellung.
- **Nur Licht** sperrt den Duft beim Einschalten und schaltet Halo und Schriftzug ein.
- **Beides aus** schaltet Valora ein und lässt Duft und Licht aus.

Die Auswahl wird pro Gerät im aktuellen Browser gespeichert und greift beim Einschalten
über die App, auch per Szene oder Timer. Eine Auswahl ändert den laufenden Betrieb
nicht. Die Direkttasten haben Vorrang. Die Tasten am Gerät, Zeitpläne, Home Assistant
und der Neustart verwenden weiterhin den am Diffusor gespeicherten Zustand.

### Intensität und Pausen

Die verfügbare Nebelzeit pro Zyklus entspricht der Zyklusdauer × maximaler Nebelzeit
in Prozent × Intensität in Prozent. Bei 30 Sekunden und 20 % sind es bei halber
Intensität rund 3 Sekunden, bei voller rund 6 Sekunden für alle Düfte zusammen.
Höhere Intensität lässt weniger Pause bis zum nächsten Zyklus. Die 350 ms zwischen
Kanälen bleiben erhalten. Die Firmware berücksichtigt Füllstand, Durchsatz und
Duftstärke und sammelt sehr kleine Anteile bis zum Mindeststoß von 1 Sekunde an.
**Dosierung & Lüfter** zeigt den rechnerischen Richtwert für deine Einstellungen.

### Freie Plätze und Szenen-Filter ab 0.6.2

Ein Platz ohne Duft – per NFC als leer oder unbekannt erkannt oder manuell geleert –
wird von der Firmware nie angesteuert: keine Dosierung, kein Kartuschen-Test. Nur ein
ausdrücklicher Solo-Test im **Testmodus** darf ihn schalten. Im Mixer ist der Platz
gesperrt. Unter **Szenen** zeigt der Filter standardmäßig die verfügbaren Reisen;
umschaltbar auf „Fehlt etwas“ oder „Alle“, dazu Filter nach einzelnem Duft und
Kollektion. **Einzeldüfte** startet einen eingesetzten Duft pur.

### Zweites WLAN ab 0.6.3

Unter Gerät → WLAN lässt sich ein zweites Netz eintragen, z. B. der iPhone-Hotspot.
Beim Start probiert Valora erst das Heim-WLAN, dann das zweite. Fällt das verbundene
WLAN im Betrieb 45 s aus, wechselt sie zum anderen. Im Setup-Modus sucht sie jede
Minute nach einem bekannten WLAN und startet neu, sobald eins da ist.
Passwortfelder leer lassen = unverändert.

### Home-Assistant-Karte ab 0.6.4

`ha/valora-app-card.js` ist die komplette App als Lovelace-Karte (`type: custom:valora-app-card`).
Sie spricht über MQTT mit dem Gerät (`valora/<id>/api/<pfad>`, Nutzlast `<id>\n<form-daten>`,
Antwort auf `valora/<id>/resp`) und funktioniert dadurch auch unterwegs. WLAN, MQTT,
Neustart und Update-Passwort gehen aus Sicherheitsgründen nur direkt am Gerät.
Die Karte braucht einen HA-Benutzer mit Administratorrechten (MQTT-Abonnement).
Nach jeder App-Änderung neu erzeugen: `python3 tools/make_ha_card.py`.

### Weitere Funktionen

- **Raum** zeigt deinen Diffusor vor dem Motiv der gewählten Szene. Wische auf dem
  Gerät oder dem Titel nach links oder rechts, um eine Szene anzusehen. Die Pfeile
  führen zur selben Vorschau. „Szene starten“ wendet die Mischung und das Licht an
  und schaltet das Gerät ein. Mit dem Kreuz kehrst du zur aktuellen Anzeige zurück.
- **Intensität** steuerst du mit dem Regler, durch senkrechtes Ziehen am Gerät
  oder mit Plus und Minus im Holzstreifen. Die große Taste in der Mitte schaltet
  das Gerät ein und aus. Daneben findest du Timer, Boost, Licht und Mixer.
  Die App zeigt den zuletzt gemeldeten Nebelstoß. Unter zwei Sekunden lange Stöße
  können zwischen die Statusabfragen fallen. Der Halo wird lokal berechnet, seine
  Phase und zufällige Effekte können vom Gerät abweichen.
- **Duftreisen** verbindet 41 Szenen mit 16 eingebetteten Motiven. Tippe auf den
  Szenennamen oder öffne „Duftreisen“. Über „Alle Szenen“ kannst du nach verfügbaren
  Mischungen oder einer der fünf Kollektionen filtern. Unter „Eigene Szenen“
  verwaltest du Rezepte und VALORA1-Codes. Das Gerät speichert bis zu 16 Szenen
  einschließlich eigener Rezepte.
- **Mixer** zeigt die vier Duftfarben in einer Kugel. Ziehe die Perle zu einem
  Duft oder stelle die Anteile einzeln ein. Unter **Lichtstil** siehst du die Vorschau
  aller 17 Effekte. Wische auf dem Smartphone durch die Effektleiste.
- **Zeitplan** zeigt die Zeitblöcke des ausgewählten Wochentags im Tagesbogen.
  Ziehen am Bogen verschiebt einen Zeitblock. Die Firmware prüft Anfang und Ende
  nur an markierten Wochentagen. Für einen Zeitraum über Mitternacht muss auch
  der Folgetag ausgewählt sein, damit Valora ausschaltet.
- Beim Szenenwechsel im Speicher werden betroffene Zeitpläne vor dem Umordnen pausiert.
  Pläne ohne passende Szene bleiben deaktiviert. Derselbe Browser merkt sich bei unverändertem Plan die fehlende Szene und ordnet sie beim Wiedereinsetzen wieder zu. Prüfe den Plan vor dem erneuten Aktivieren.
- Über das Reglersymbol oben rechts erreichst du die Geräteeinstellungen. Tippe im Raum
  unter „Kartuschen“ auf eine Flasche zum Anlernen, Nachfüllen oder Kalibrieren. Teste Mesh-Plättchen nur mit
  eingesetzter Flasche und feuchtem Docht. „Alles stoppen“ beendet Tests. Für den
  normalen Betrieb gibt es die Ein/Aus-Taste und die Duftsperre.
- Die klassische Ansicht aus v0.4.8 liegt unter http://valora.local/klassisch und ist
  unter „Firmware & Updates“ verlinkt. Die einfachen Seiten /wifi und /update bleiben verfügbar.
  Verwende Valora nur in einem vertrauenswürdigen lokalen Netz. HTTP ist unverschlüsselt.

### Rückkehr zur alten App

Ein Downgrade über die Update-Funktion ist nicht möglich.
Veröffentliche im Notfall den alten Stand mit einer neuen, höheren Versionsnummer.

## Lokale Entwicklung und Test

Die eigenständige App steht in `app/index.html`. Die 16 Motive sind zusammen als
AVIF eingebettet. Die Schrift Manrope ist als WOFF2-Teilmenge
eingebettet (Lizenz in `app/OFL.txt`). Die klassische Datei bleibt unverändert.
Nach jeder Änderung den Header einschließlich Icon neu erzeugen.

```sh
python3 -m pip install numpy pillow playwright
python3 -m playwright install chromium
python3 tools/make_header.py
python3 tools/make_ha_card.py
g++ -std=c++17 tools/check_lights.cpp -o /tmp/check_lights && /tmp/check_lights
python3 tools/check_app.py --shots ../screenshots
python3 tools/mock_server.py
```

Mock und Tests benötigen Python 3.10+ und Node.js 18+ im PATH. Der Mock unter
http://127.0.0.1:3000 läuft ohne Hardware. Er verwendet die Simulation der Demo in
einem separaten Node-Prozess. Die Tests starten einen eigenen Mock auf einem freien Port.
Der simulierte Updatevorgang schreibt keine Firmware und kontaktiert kein Gerät.
Für Tests des Passwortwechsels optional VALORA_MOCK_PASSWORD als Umgebungsvariable
setzen. Ohne Vorgabe erzeugt der Server für die Sitzung einen Zufallswert.

```sh
python3 tools/mock_server.py --port 3001 --ap
python3 tools/mock_server.py --port 3002 --nfc unknown --delay 400
python3 tools/mock_server.py --port 3003 --fail
```

Nur im Mock lassen sich Zustände per POST /mock zur Laufzeit setzen. Zum Beispiel
`curl -H 'Content-Type: application/json' -d '{"delay":250,"fail":false,"nfc":"empty","state":{"alock":true}}' http://127.0.0.1:3000/mock`.
NFC-Optionen sind known, unknown, empty und none. Der Mock simuliert Status und
Bedienung. Impulsdauer, Zeitverhalten, WLAN, NFC und Update-Reboot sind vereinfacht.
Die Gerätegrenzen und das Build-Profil stehen im Sketch und im GitHub-Workflow.
Ein manueller Workflow-Start mit einer bisher unveröffentlichten Version erzeugt
auch auf einem Entwicklungsbranch ein Release.
