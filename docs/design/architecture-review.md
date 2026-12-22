# Review der geplanten Router-Architektur

Stand 17.12.2026 · [Architekturentwurf](architecture.md) · Schwerpunkt MVP und Plugin-ABI v1

**Empfehlung** — Mit einem kleinen Prototyp für den Empfangs- und Weiterleitungspfad beginnen. Vor dem Ausbau auf Mesh und vor der Freigabe der Plugin-ABI müssen die Garantien für Instanzen, Lifecycle und Quellzuordnung geklärt sein. Die Trennung von Discovery, Routing und Verarbeitung ist dafür eine gute Grundlage.

Das Review basiert auf dem Entwurf und einer Quellcodeprüfung von Cyclone DDS 11.1.0-4-g90f363d9. Im Router-Repository gibt es noch keinen ausführbaren Datenpfad. Die folgenden Tests sind Abnahmekriterien. Der Produktvergleich in Abschnitt 14 war nicht Gegenstand der Prüfung.

## P0 · Vor der Festlegung des Datenpfads klären

### 1. Der Standard-Reader erhält nicht jedes Lifecycle-Ereignis

[Anforderung 2](architecture.md#L12) · [Opaque-Modus](architecture.md#L103) · [Sample-API](architecture.md#L344)

Ein Writer sendet für denselben Key unmittelbar hintereinander `write → dispose → write`. Der Router liest erst danach. Cyclones Standard-Reader-Cache kann die Zustandsänderung mit einem ungelesenen Sample zusammenfassen. Ein weiteres Sample kann eine ausstehende Zustandsmeldung verdrängen. Auch mit bekanntem Typ und Keyhash lässt sich dann die ursprüngliche Ereignisfolge aus `dds_takecdr` nicht rekonstruieren. `dds_forwardcdr` kann nur weitergeben, was den Router erreicht.

**Empfehlung.** Festlegen, ob der Router den beobachtbaren DDS-Instanzzustand oder jede empfangene Operation erhalten soll. Für die geforderte Weiterleitung einzelner Operationen einen eigenen Reader History Cache über `dds_create_reader_rhc` erproben. Dabei kombinierte Operationen wie Write-Dispose als Daten mit Statusbits modellieren. Die drei exklusiven Sample-Arten im Entwurf reichen dafür nicht aus.

**Abnahmetest.** Den Router-Worker pausieren, bei zuverlässiger Übertragung und ausreichender History die obige Folge sowie Write-Dispose und Unregister einspeisen. Am Router-Eingang und vor dem Ausgangsschreiben Key, Statusbits, Reihenfolge und Quellzeit vergleichen. Den finalen Zustand zusätzlich mit einem Ziel-Reader prüfen.

Referenzen für Cyclone DDS 11.1.0 — [Cache-Semantik](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsc/src/dds_rhc_default.c#L52), [CDR-Lesepfad](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsc/src/dds_read.c#L211), [eigener Reader-Cache](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsc/include/dds/dds.h#L2028).

### 2. Ohne Keyhash kann bereits der Eingang Daten verschiedener Instanzen verdrängen

[Opaque-Garantien](architecture.md#L107) · [offene Keyhash-Fragen](architecture.md#L442)

Bei `KEEP_LAST(1)` schreibt eine Quelle A1 und B1 für zwei verschiedene Keys. Fehlen Typ und Keyhash, kann der Router die Keys aus den vollständigen Nutzdaten im Allgemeinen nicht bestimmen. Ordnet er beide Samples derselben Cache-Instanz zu, verdrängt B1 bereits am Eingang A1. `KEEP_ALL` am Ziel-Writer kommt dafür zu spät. Ein endliches Ressourcenlimit garantiert auch dort keinen letzten Wert pro Instanz.

**Empfehlung.** Für diesen Fall einen begrenzten Empfangspuffer ohne instanzbezogene Verdrängung vorsehen und das Verhalten bei Überlast festlegen. Instanzabhängige Funktionen wie `per="instance"` bei fehlender Identität explizit ablehnen oder pausieren. Die Garantie „vollständig korrekt“ bei vorhandenem Hash an einen nachgewiesenen Empfangs- und Sendepfad knüpfen. Cyclone stellt im Fragment einen Keyhash-Offset bereit. Der Sendepfad fügt den Hash abhängig von den Anforderungen der Reader hinzu. Ein Hash allein liefert bei einem MD5-Keyhash keine serialisierten Key-Bytes für einen Ziel-Reader, der diese benötigt.

**Abnahmetest.** A1, B1, A2 und Dispose(B) mit und ohne Inline-Keyhash senden. Zusätzlich einen nur per Hash signalisierten Dispose mit langem Schlüssel prüfen. Live-Reader und spät beitretenden Reader getrennt auswerten. Bei erschöpftem Puffer muss das konfigurierte Verhalten messbar sein.

Referenzen für Cyclone DDS 11.1.0 — [Fragment-Metadaten](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/include/dds/ddsi/ddsi_radmin.h#L104), [Sendepfad](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/src/ddsi_transmit.c#L107).

### 3. Der Discovery-Filter allein verhindert Rückkopplungen im Mesh nicht

[Discovery](architecture.md#L63) · [Mesh](architecture.md#L131) · [MVP](architecture.md#L410)

In A und B existiert je ein externer Writer für dasselbe Topic. Beide Richtungen haben damit bereits einen Reader. Der Router-Writer in B kann zum Router-Reader in B passen, auch wenn die Discovery ihn beim Anlegen von Bridges ignoriert. So kann ein Sample aus A über B nach A zurücklaufen. Das funktioniert bereits mit einem einzigen Router-Prozess.

**Empfehlung.** Eigene Publikationen im Datenpfad vor Transforms und Processors zuverlässig ausschließen. Bei gemeinsamem Participant pro Domain die passende Ignore-Local-QoS prüfen. Bei mehreren Participants eigene Writer eindeutig identifizieren. Den Schutz vor weiteren Router-Prozessen separat spezifizieren.

**Abnahmetest.** Beide externen Writer vor dem Test matchen lassen. Genau ein Sample in A senden. In B muss es einmal ankommen, in A darf keine zurückgeroutete Kopie erscheinen. Danach dürfen die Schreibzähler ohne neue Eingaben nicht weiter steigen. Den Test mit drei Domains wiederholen.

## P1 · Vor der jeweiligen Schnittstelle entscheiden

### 4. Gleiche Namen belegen keine Typkompatibilität

[Typauflösung](architecture.md#L79) · [automatisches Upgrade](architecture.md#L97) · [Typprüfung](architecture.md#L353)

Domain A sendet eine alte Version von `Pose` ohne TypeInformation. In B heißt der Typ ebenfalls `Pose`, aber zwei gleich große Felder sind vertauscht. Ein aus B übernommener Deskriptor kann die Bytes erfolgreich und fachlich falsch interpretieren. Die Hash-Prüfung zwischen diesem Deskriptor und einem Plugin bestätigt dabei nur deren gegenseitige Übereinstimmung.

**Empfehlung.** Die Herkunft der Typinformation speichern. Für typisierte Verarbeitung einen passenden Quell-TypeIdentifier oder eine explizite Zuordnung durch den Betreiber verlangen. Fremde Typen allein aufgrund gleicher Namen als Kandidaten führen. Bei widersprüchlichen Kandidaten kein automatisches Upgrade durchführen.

**Abnahmetest.** Zwei gleichnamige, inkompatible Typen in wechselnder Discovery-Reihenfolge anbieten. Die Legacy-Quelle darf in beiden Fällen ohne explizite Zuordnung keinen typisierten Callback auslösen.

### 5. Gruppierung und Fan-in brauchen eindeutige Quellzuordnung

[Fan-out, Fan-in und Gruppierung](architecture.md#L133) · [Partition-Split](architecture.md#L173)

Ein Writer publiziert mit den Partitionen `robot4` und `robot5`. Zwei Reader mit jeweils einer dieser Partitionen können beide dasselbe Sample erhalten. Das Sample weist keine einzelne Zielpartition aus. Außerdem erzeugen zwei Writer in der Zieldomain für denselben Topic-Key keine getrennten DDS-Instanzen. Ein Dispose aus einer Quelle kann damit den gemeinsamen Zustand betreffen.

**Empfehlung.** Die Quellpublikation über Domain und Writer-GUID identifizieren. Für jede Publikation die zulässigen Kanten aus dem gesamten Partition-Set und der QoS berechnen. Bei überlappenden Readern pro Publikation und Kante genau einen Empfangspfad bestimmen. Für kollidierende Keys explizit zwischen gemeinsamer Instanz und Trennung per Topic oder Key-Umschreibung wählen. Eine Key-Umschreibung benötigt Typwissen.

**Abnahmetest.** Überlappende Partitionen und Wildcards dürfen je ausgewählter Kante nur eine Kopie liefern. Für zwei Quellen mit demselben Key anschließend Dispose und Unregister einer Quelle testen, während die andere weiterschreibt.

### 6. Übersprungene Feldfilter lassen ausgeschlossene Daten passieren

[Standardverhalten](architecture.md#L125) · [Beispielroute](architecture.md#L245)

Läuft ein TypeLookup ins Timeout, entfällt standardmäßig auch ein Feldfilter. Eine Route, die nur freigegebene Datensätze durchlassen soll, liefert dadurch gerade während des Starts ungefilterte Daten. Ähnliches gilt für eine vorgeschriebene Feldlöschung.

**Empfehlung.** Bei fehlendem Typ für Feldfilter und verpflichtende Änderungen standardmäßig die betroffene Kante pausieren oder das Sample verwerfen. Ein unverändertes Weiterleiten muss ausdrücklich konfiguriert sein. Reine Opaque-Routen können unabhängig weiterlaufen.

**Abnahmetest.** TypeLookup verzögern und ein ausgeschlossenes Sample parallel an eine gefilterte und eine reine Opaque-Kante schicken. Nur die Opaque-Kante darf es ausgeben. Nach erfolgreicher Typauflösung muss der Filter greifen.

### 7. Die Plugin-ABI deckt die geplanten eingebauten Komponenten noch nicht ab

[Gemeinsame Schnittstelle](architecture.md#L38) · [Processor-API](architecture.md#L319) · [Accessoren](architecture.md#L331)

Ein externes Plugin kann mit den gezeigten Accessoren weder die Quellpartitionen eines Samples noch seine Instanzidentität abfragen. Für `latest` fehlt eine geregelte Möglichkeit, Samples über den Callback hinaus zu behalten. Für selbst erzeugte typisierte Outputs fehlt Unregister. Beim Fan-out kann ein über `sample_as` geteilter, veränderbarer Zeiger Änderungen bereits vor `commit` auf andere Kanten übertragen.

**Empfehlung.** Vor ABI v1 Quellmetadaten, optionale Instanzidentität, Statusbits, Lebensdauer und Besitzregeln festlegen. Nur lesbaren Zugriff auf geteilte Daten geben und vor dem ersten schreibenden Zugriff eine private Kopie erzeugen. Das Verhalten beim Ersetzen von CDR und die Invalidierung bereits dekodierter Daten definieren.

**Abnahmetest.** Partition-Split und `latest` exemplarisch als externe C-Plugins nur mit öffentlichen Headern bauen. Im Fan-out eine Kante ändern und die andere byteweise mit dem Original vergleichen. Gespeicherte Samples beim Abschalten des Processors freigeben und mit AddressSanitizer prüfen.

## P2 · Konfiguration vor dem Start validieren

### 8. Bidirektionale Transforms sind nicht generell umkehrbar

[Bidirektionale Routen](architecture.md#L135) · [eingebaute Transforms](architecture.md#L144)

Wenn zwei Partitionen auf `default` abgebildet werden, ist die Rückrichtung mehrdeutig. Auch gelöschte Felder und verworfene Samples lassen sich nicht rekonstruieren.

**Empfehlung und Test.** Eine automatische Rückrichtung nur für nachweislich eindeutige Abbildungen erzeugen. Für andere Fälle zwei gerichtete Pipelines verlangen. Eine bidirektionale 2-auf-1-Abbildung muss beim Laden mit Routennamen und betroffener Regel abgelehnt werden. Ein eindeutiges Präfix-Mapping muss den Hin- und Rückweg bestehen.
