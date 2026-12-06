# Aquarea Panel — ontwikkelafspraken

- Dit is een zelfstandig ESP-IDF-project voor Waveshare ESP32-P4-WIFI6-Touch-LCD-4B,
  artikelnummer 31416. Gebruik ESP-IDF v6.1.1; zie README.md voor buildcommando's.
- Huidige basis is de LVGL-benchmarkdemo met wifi, lokale HTTP-OTA en rollback.
  Voeg functionaliteit toe binnen de
  opdracht van de gebruiker. De eerste productversie krijgt actuele waarden en
  bediening via HeishaMon, zonder historie, SD-logging of historische grafieken.
- Het beoogde product werkt zelfstandig met een eigen MQTT-broker. Homey kan
  aanvullend worden gebruikt en is geen vereiste voor de bediening.
- Identificeer vóór flashen de werkelijke chiprevisie, schermvariant, seriële
  poort en bestaande configuratie. Het huidige profiel selecteert P4 rev >=3.0.
  Niet zonder opdracht flashen, wissen, eFuses schrijven of C6-firmware vervangen.
- Houd compileerresultaten, desktoptests en fysieke boardtests expliciet uit elkaar.
- Gebruik bestaande drivers en componenten. Behoud herkomst en licenties van
  de meegekopieerde Waveshare BSP; wijzig die alleen als dat nodig is.
- Wijzig gegenereerde `managed_components/`, `components/gen_bmgr_codes/`,
  `dependencies.lock` en buildbestanden niet handmatig. Laat de hulpmiddelen
  ze genereren. Bewaar de gegenereerde dependencylock wel in Git.
- Bewaar herhaalbare configuratie in sdkconfig.defaults-bestanden; commit geen
  wachtwoorden, lokale sdkconfig of buildoutput.
- Voer bij firmwarewijzigingen een passende build uit. Behoud redelijke time-outs,
  reconnectgedrag, begrensd geheugenverbruik en vrijgave van resources.
- Omzeil geen beveiligingen van de warmtepomp. Bedieningscommando's moeten
  worden gevalideerd en via verse statusgegevens worden gecontroleerd.
- OTA schrijft alleen het inactieve appslot en selecteert het pas na volledige
  validatie. OTA heeft op verzoek geen wachtwoord. Behoud uploadlimieten, abortpaden en
  opstartbevestiging. Controleer foutpaden met `python3 tests/test_ota_upload.py`.
- Voeg geen plan- of rapportbestanden toe tenzij daarom gevraagd wordt.
