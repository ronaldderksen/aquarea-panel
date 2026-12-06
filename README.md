# Aquarea Panel

Zelfstandig ESP-IDF-project op basis van de officiële Waveshare LVGL 9-demo
voor de **ESP32-P4-WIFI6-Touch-LCD-4B** (artikelnummer 31416, 720 × 720).

De firmware start de LVGL-benchmark, zet de schermhelderheid op 50% en kan via
wifi een lokale OTA-uploadpagina aanbieden. MQTT, HeishaMon en een eigen
thermostaatinterface zijn nog niet toegevoegd. Versie 1 krijgt actuele waarden en
bediening; historie en historische grafieken blijven bij Homey.

## Ontwikkelomgeving

- ESP-IDF **v6.1.1**, met de tools voor `esp32p4` geïnstalleerd.
- Python-omgeving van ESP-IDF, hier aangemaakt met Python 3.13.
- Board Manager-helper **esp-bmgr-assist 0.8.4**.
- Internet voor het downloaden van componenten bij de eerste build.

Het board hoeft niet aangesloten te zijn om te compileren.

## Eerste build op deze Mac

Activeer ESP-IDF en ga naar dit project:

```bash
source /Users/ronald/Projects/git/esp32/esp-idf/export.sh
cd /Users/ronald/Projects/git/esp32/aquarea-panel
idf.py --version
```

Installeer de helper in de actieve ESP-IDF Python-omgeving en genereer de
boardconfiguratie:

```bash
python -m pip install "esp-bmgr-assist==0.8.4"
idf.py bmgr -b esp32_p4_wifi6_touch_lcd_4b
```

Selecteer bij een nieuwe checkout het target en bouw de firmware:

```bash
idf.py set-target esp32p4
idf.py build
```

`set-target` is alleen nodig bij de eerste configuratie. Het kan bestaande
build- en configuratiebestanden opnieuw aanmaken; gebruik voor gewone volgende
builds alleen `idf.py build`.

Resultaten:

- `build/aquarea_panel.bin`: applicatiefirmware.
- `build/aquarea_panel.elf`: executable met debuginformatie.
- `build/bootloader/bootloader.bin`: bootloader.
- `build/partition_table/partition-table.bin`: partitietabel.
- `build/ota_data_initial.bin`: initiële selectiegegevens voor OTA.
- `build/flash_args`: de bij deze build horende flashparameters.

## Volgende builds

Vanuit de projectmap:

```bash
./build.sh
```

Dit script activeert ESP-IDF op deze Mac en voert `idf.py build` uit.
Het wisselt zelf naar de projectmap, zodat je het ook vanaf een andere map kunt
aanroepen. Dezelfde stappen handmatig in een nieuwe Terminal:

```bash
source /Users/ronald/Projects/git/esp32/esp-idf/export.sh
cd /Users/ronald/Projects/git/esp32/aquarea-panel
idf.py build
```

Op een andere computer vervang je de paden door die van je eigen checkouts.

## Wifi en OTA instellen

Activeer ESP-IDF, open de projectmap en voer uit:

```bash
idf.py menuconfig
```

Open **Aquarea Panel** en vul in:

- **Wi-Fi SSID**: je 2,4 GHz-netwerk.
- **Wi-Fi password**: het WPA2/WPA3-wachtwoord.

Sla op en bouw opnieuw met `./build.sh`. Deze waarden staan in de genegeerde
lokale `sdkconfig` en worden in de firmware opgenomen. Deel geen firmware met
persoonlijke inloggegevens. Met een lege SSID blijft de demo bruikbaar zonder
netwerk. De updatepagina start zodra wifi is geconfigureerd en heeft op verzoek
geen OTA-wachtwoord.

Wifi gebruikt ESP-Hosted **3.0.10** en ESP-WiFi-Remote **1.6.5**, overeenkomstig
het dependencybestand van het Waveshare-wifivoorbeeld. De SDIO-configuratie
selecteert CMD=19, CLK=18, D0=14, D1=15, D2=16, D3=17 en C6-reset=54,
overeenkomstig het meegeleverde schema. De firmware op de fysieke C6 moet bij
deze hoststack passen; dit is nog niet op een board geverifieerd. De P4-update
vervangt geen C6-firmware.

## OTA gebruiken

De **eerste installatie van deze OTA-basis vereist USB**, inclusief de nieuwe
bootloader en partitietabel. De oude demo kan deze overstap niet via wifi maken.
De storage-partitie verhuist; stel eventuele bestaande bestanden eerst veilig.
Er wordt hier niet automatisch een apparaat geflasht, gewist of geformatteerd.

Na configuratie en installatie:

1. Bekijk de seriële logs voor `Updatepagina: http://<ip-adres>/`.
2. Open dit adres op je Mac op hetzelfde lokale netwerk.
3. Wacht tot de opstartcontrole gereed is en kies
   `build/aquarea_panel.bin` uit de nieuwe build.
4. Klik op **Update installeren** en bevestig. Upload geen bootloader,
   partitietabel of samengevoegde flashimage.
5. Na een geslaagde upload herstart het paneel. Open de pagina opnieuw om de
   versie en het actieve slot te controleren. Verhoog `PROJECT_VER` in
   `CMakeLists.txt` voor een herkenbaar nieuw versienummer.

### Uploaden met curl

Vanuit de projectmap kun je dezelfde upload zonder browser doen:

```bash
./upload.sh 192.168.1.50
```

Vervang het adres door dat van het paneel. Een volledig webadres mag ook:

```bash
./upload.sh http://192.168.1.50
```

Dit script uploadt uitsluitend de meest recente standaardbuild uit
`build/aquarea_panel.bin`. Het start geen build en activeert ESP-IDF niet.
Het werkt ook wanneer je het vanuit een andere map aanroept. Ontbreekt het
bestand, dan stopt het script. HTTP-fouten, verbindingsfouten en time-outs geven
een foutstatus terug. Een upload wordt alleen als geaccepteerd gemeld bij
`202 Accepted`; er wordt niet automatisch opnieuw geprobeerd of geredirect.

Het HTTP-endpoint streamt maximaal één appslot (8 MiB), met 4 KiB werkbuffer,
een ontvangtijdslimiet van 15 seconden per geblokkeerde read en een totale
uploadtermijn van 120 seconden. Het accepteert alleen een P4-applicatie met
projectnaam `aquarea_panel` en een aangehechte SHA-256. ESP-IDF controleert
vervolgens het gehele image. Pas daarna wordt het opstartslot veranderd.
Een mislukte upload wordt afgebroken zonder het actieve firmwareslot te wissen.
Firmware/checksumcontrole is geen cryptografische handtekening van de maker.

De pagina gebruikt **HTTP zonder wachtwoord**. Apparaten die het paneel over
het lokale netwerk kunnen bereiken, kunnen firmware uploaden. De server staat
geen cross-origin toegang toe en accepteert alleen ruwe binaire uploads.

### Opstartcontrole en rollback

Bootloader-rollback is ingeschakeld, ook bij bestaande sdkconfig-bestanden van
de demo. De nieuwe firmware wordt pas bevestigd nadat minimaal 30 seconden
zijn verstreken, de LVGL-timer nog loopt en, bij geconfigureerde wifi,
een IP-adres is verkregen. Tot die tijd worden nieuwe uploads geweigerd.

Een mislukte lokale initialisatie of ontbrekende GUI-heartbeat na 60 seconden
leidt bij een pending OTA tot een poging om terug te vallen op het vorige slot.
Als een nieuwe firmware vóór bevestiging crasht of wordt gereset, kiest de
bootloader de vorige geldige firmware, mits die beschikbaar is. Wifi-uitval
alleen veroorzaakt geen geforceerde rollback: verbinden wordt met backoff
herhaald en de bevestiging wacht op herstel. Aanhoudende C6-transportfouten
kunnen volgens de ESP-Hosted-configuratie wel een systeemreset veroorzaken.

Dit is een opstartcontrole, geen garantie dat iedere latere functie werkt.
Op de allereerste USB-installatie bestaat nog geen vorige werkende OTA-versie.
NVS en storage staan buiten de appslots en worden bij een normale app-OTA niet
gewist. Latere wijzigingen van opslagformaten moeten met rollback compatibel zijn.

## OTA testen zonder board

```bash
python3 tests/test_ota_upload.py
python3 tests/test_upload_script.py
```

Deze hosttests compileren de echte uploadflow met gesimuleerde transport- en
flashcallbacks en AddressSanitizer/UndefinedBehaviorSanitizer. Ze testen TCP-
fragmentatie, voortijdige EOF/time-outs, schrijffouten, verificatiefouten,
slotselectie en grootte-/tijdslimieten. Ze emuleren geen
ESP-flash, ESP-IDF-imagevalidatie, HTTP-server, wifi of bootloader.
De curl-scripttests gebruiken een lokale HTTP-stub en controleren de exacte
bestandsoverdracht, HTTP-fouten, ontbrekende firmware en dat er niet wordt gebouwd.

ESP-IDF-builds en hosttests zijn uitgevoerd op macOS arm64. Echte browserupload,
C6-wifi, stroomonderbreking en rollback moeten nog op de fysieke hardware worden
getest. De uploadpagina is in Chrome visueel gecontroleerd en interactief getest
met een gesimuleerde HTTP-API; dit bewijst geen werking van de ESP HTTP-server.

## Hardwareconfiguratie en flashen

Het target is `esp32p4`. De gecombineerde standaardinstellingen selecteren
siliciumrevisie **v3.0 of nieuwer** en 32 MB flash. Het boardpackage overschrijft
de PSRAM-standaard naar **200 MHz**. Dit is een buildprofiel; de revisie van het
nog te ontvangen board is niet vastgesteld.
Controleer vóór flashen de werkelijke chiprevisie, schermvariant en seriële
poort, en gebruik daarvoor een passende configuratie. Forceer geen firmware
die de chiprevisie niet ondersteunt.

Na deze controle kun je vanuit de projectmap flashen en logs bekijken:

```bash
idf.py -p /dev/cu.JOUW_POORT flash monitor
```

Vervang de poortnaam. Flashen schrijft ook de bijbehorende bootloader,
partitietabel en applicatie; houd rekening met de bestaande apparaatinhoud.
Een losse applicatie-bin is niet voldoende voor een eerste volledige installatie.
Verlaat de monitor met `Ctrl+]`.

## Opbouw en afhankelijkheden

- `main/main.c`: Waveshare-demo met OTA-start en LVGL-heartbeat.
- `main/panel_ota.c`: wifi, HTTP-server, imagecontrole en opstartbevestiging.
- `main/ota_upload.c`: geteste transportonafhankelijke uploadflow.
- `main/ota.html`: lokale firmware-uploadpagina.
- `main/Kconfig.projbuild`: wifi/OTA-instellingen en rollbackselectie.
- `main/idf_component.yml`: componentafhankelijkheden.
- `components/esp32_p4_wifi6_touch_lcd_4b/`: meegekopieerde Waveshare BSP.
- `sdkconfig.defaults.common` en `sdkconfig.defaults`: standaardconfiguratie.
- `partitions.csv`: twee appslots met OTA-selectiegegevens.
- `dependencies.lock`: door Component Manager vastgelegde dependencyversies;
  bewaar dit bestand in Git voor herhaalbare builds.

De boardpackage `waveshare/waveshare_boards` staat vast op 0.3.9, LVGL op
9.3.0 en de LVGL-adapter op 0.6.3. Component Manager downloadt de aanvullende
componenten. Dit project gebruikt geen relatieve verwijzingen naar de andere
Waveshare- of Brookesia-checkouts in `../`.

`build/`, `managed_components/`, `components/gen_bmgr_codes/` en de lokale
`sdkconfig` zijn gegenereerd en worden niet in Git opgenomen.

## Partitie-indeling

De partitietabel staat op `0x10000`; flashgrootte is 32 MiB.

| Naam | Start | Grootte | Functie |
| --- | --- | --- | --- |
| nvs | 0x11000 | 24 KiB | Instellingen |
| otadata | 0x17000 | 8 KiB | Selectie van opstartslot |
| phy_init | 0x19000 | 4 KiB | PHY-configuratie |
| ota_0 | 0x20000 | 8 MiB | Applicatieslot A |
| ota_1 | 0x820000 | 8 MiB | Applicatieslot B |
| storage | 0x1020000 | 7 MiB | SPIFFS-bestanden |
| reserve | 0x1720000 | 8,875 MiB | Niet toegewezen |

## Herkomst

Bron: <https://github.com/waveshareteam/ESP32-P4-WIFI6-Touch-LCD-4B>,
commit `642bb78010b6a5782d3ee88fefcb08206391db9e`:

- `examples/esp-idf/lvgl-v9/`;
- `examples/esp-idf/common/sdkconfig.defaults`;
- `examples/factory/components/esp32_p4_wifi6_touch_lcd_4b/`.

Voor deze zelfstandige kopie zijn de CMake-paden en projectnaam aangepast en
is het boardpackage vastgezet. De BSP-broncode is behouden. De demo-opstartcode
is uitgebreid met OTA en een GUI-heartbeat; de LVGL-benchmark zelf blijft behouden.
De oorspronkelijke Apache-2.0-licentie staat in `LICENSE`; externe componenten
behouden hun eigen licenties.
