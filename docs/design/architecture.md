# Cyclone DDS Router – Architektur

Status: Entwurf, Grundlage für die initiale Implementierung. Stand 2026-12-20, überarbeitet nach dem [Review](architecture-review.md) und auf ein Modell mit kleinem Kern umgebaut.

## 1. Ziel

Ein Router für Eclipse Cyclone DDS. Er leitet DDS-Daten zwischen Domains weiter (1:1, Fan-out, Fan-in, Mesh), schreibt dabei Topic, Partition und QoS um und verarbeitet Daten: Transformation, Aggregation, Split und Merge. Funktional soll er mit RTI Routing Service gleichziehen.

Der Router selbst bleibt dabei klein. Er ist ein Host für Routen und Plugins. Alle Funktionen, auch die mitgelieferten, sind Plugins gegen eine C-API.

## 2. Verbindliche Anforderungen

1. **Das Executable wird nie neu kompiliert.** Nutzer laden `cyclonedds-router` herunter und betreiben es mit einer Konfigurationsdatei. Alles Typ- oder Logikspezifische kommt zur Laufzeit dazu: als Typdefinition in der Konfiguration oder als Plugin.
2. **Ohne jede Typinformation muss funktionieren:**
   - Weiterleiten aller Daten, inklusive dispose und unregister
   - Topic-Rename
   - Partition-Mapping (Prefix, Postfix, Ersetzen, Regex)
   - QoS-Overrides auf der Zielseite
   - Include- und Exclude-Filter auf Topic-, Typ- und Partitionsnamen
   - Rate-Limit
   - Merge sowie Split nach Quelle oder Partition

   Das gilt auch für Teilnehmer ohne XTypes-TypeInformation oder mit abgeschalteter Type Discovery.
3. **Typen kommen von der Quelle oder vom Nutzer.** Entweder aus der TypeInformation der Quelle (das TypeObject wird per TypeLookup angefragt) oder vom Nutzer bereitgestellt: als IDL-Datei zur Laufzeit oder als Types-Plugin. Sonst wird opaque weitergeleitet.
4. **Plugins gegen eine reine C-API.** In welcher Sprache jemand ein Plugin schreibt (C, C++, Rust, …), entscheidet er selbst. Eine Plugin-Bibliothek kann beliebig viele Komponenten enthalten: Transforms, Processors und Typen.
5. **n:m-Routing zwischen Domains**, z. B. 3 → 4,5 oder 4,5 → 9, sowie Mesh.
6. **Funktionsumfang wie RTI Routing Service**, umgesetzt als mitgelieferte Plugins:
   - Processors mit n Inputs und m Outputs (Aggregation, Split, Merge, Join, Typkonvertierung)
   - Feldtransformationen per Konfiguration
   - Statische Routen
   - Monitoring und Remote-Administration
   - Hot-Reload der Konfiguration
7. **Kleiner Kern.** Der Router implementiert so wenig Speziallogik wie möglich (Abschnitt 3).
8. **Passt ins Cyclone-Ökosystem:** CMake, `dds_`-Namensschema, XML-Konfiguration mit XSD, CUnit/ctest, Sphinx-Doku, Lizenz EPL-2.0 OR BSD-3-Clause.

## 3. Grundprinzipien

**Für den kleinen Kern:**

1. **Was Cyclone kann, nutzt der Router, statt es nachzubauen.** Typauflösung, Loop-Schutz, Lebenszyklus von Instanzen, Konfiguration pro Domain, Serialisierung, Threads und Laden von Bibliotheken kommen aus Cyclone und `ddsrt`.
2. **Was allgemein nützlich ist, gehört upstream in Cyclone,** nicht in den Router (Abschnitt 10).
3. **Funktionen sind Plugins.** Der Kern kennt keine einzige Mapping-, Filter- oder Verarbeitungsregel, nur die Pipeline, die sie ausführt. Auch die mitgelieferten Komponenten sind eigene Bibliotheken gegen dieselbe ABI wie Nutzerplugins.
4. **Ablehnen ist billig, Behandeln ist teuer.** Mehrdeutige Konfigurationen lehnt der Router ab, statt sie mit Speziallogik aufzulösen.

**Für das Verhalten:**

- **Serialisiert zuerst, typisiert bei Bedarf.** Daten werden serialisiert weitergeleitet. Deserialisiert wird nur, wenn ein Plugin es braucht, und dann einmal pro Sample.
- **Jede Operation wird weitergegeben, nicht nur der Zustand.** Write, dispose, unregister und Kombinationen davon gehen in Reihenfolge und mit dem Quell-Zeitstempel weiter. Den bloß beobachtbaren Instanzzustand weiterzugeben reicht nicht.
- **Typwissen ist nie Voraussetzung fürs Weiterleiten.** Kanten ohne typabhängige Komponenten laufen immer. Kanten mit Komponenten, die einen Typ brauchen, werden erst angelegt, wenn der Typ bekannt ist. Ungefiltert läuft also nichts durch.
- **Bibliothek plus dünne CLI.** `libcyclonedds-router` ist einbettbar, `cyclonedds-router` ist das Executable.

## 4. Kern, Plugins und Cyclone

```
 ┌──────────────────────────── cyclonedds-router (Kern) ────────────────────────────┐
 │  Config ─▶ Domains ─▶ Discovery ─▶ Bridges (je Kante: Reader-Cache, Worker)      │
 │                                     │                          │                  │
 │                               Type Resolver              Pipeline-Host ◀── Plugin-Loader
 │                                                          (Transforms, Processors) │
 │  Statistik-Zähler · Hot-Reload                                                    │
 └───────────────────────────────────────────────────────────────────────────────────┘
        ▲ mitgelieferte Plugins                 ▲ Nutzer-Plugins
        │ std-transforms, std-processors,       │ eigene Transforms, Processors, Typen
        │ std-field, std-filter, admin
 ┌──────┴───────────────────────────── Cyclone DDS ─────────────────────────────────┐
 │  Domains, Discovery, TypeLookup, Dynamic Types, Sertype/RHC-Schnittstellen,       │
 │  ignorelocal, Writer-Lebenszyklus, ddsrt                                          │
 └───────────────────────────────────────────────────────────────────────────────────┘
```

### 4.1 Was im Kern ist

| Modul | Aufgabe |
|---|---|
| Config | XML laden und validieren, Plugins und Komponenten auflösen, Hot-Reload als Vergleich alt gegen neu |
| Domains | Eine Cyclone-Domain und ein Router-Participant pro konfigurierter Domain. Die Cyclone-Config wird unverändert eingebettet |
| Discovery | Built-in Topics lesen, Endpoints den Routen zuordnen (Include/Exclude per Glob) |
| Bridges | Reader pro Quellgruppe, ein gespiegelter Writer pro Quell-Writer und Kante (Abschnitt 6) |
| Reader-Cache | Eigener Reader History Cache: FIFO aller Operationen mit Statusbits, Writer-GUID und Quell-Zeitstempel. Auch der Verlust eines Writers ist ein Eintrag |
| Opaque-Sertype | Ein einziger Sertype für alle Bridges. Ohne Typ reicht er Bytes durch, mit Typ liefert er zusätzlich die Key-Funktionen |
| Type Resolver | Typ der Quelle über Cyclone auflösen, vom Nutzer bereitgestellte Typen zuordnen |
| Pipeline-Host | Im Worker jeder Kante die Transforms der Reihe nach ausführen, Processors versorgen |
| Plugin-Loader | Laden nach dem PSMX-Muster von Cyclone (eigene dünne Kapselung, solange Cyclone `ddsrt_dlopen` nicht exportiert), Registry, ABI-Prüfung |
| Statistik-Zähler | Zähler pro Kante und Komponente. Ausgegeben werden sie vom Admin-Plugin |

Alles andere ist kein Kern.

### 4.2 Mitgelieferte Plugins

Sie werden mit dem Executable ausgeliefert, sind aber eigene Bibliotheken.

| Plugin | Komponenten | Typ nötig |
|---|---|---|
| `std-transforms` | `TopicRename`, `Partition` (Map, Prefix, Postfix, Auswahl mit `unmatched="drop"`), `Qos` (alle drei umgesetzt), `RateLimit` | nein |
| `std-processors` | `Latest` (umgesetzt) | Keyhash oder Typ |
| `std-field` | `Field` (setzen, kopieren, löschen), `Aggregate`, `Join` | ja |
| `std-filter` | `Filter` mit Ausdrücken auf Metadaten und Feldern. Die Ausdruckssprache gehört dem Plugin, nicht dem Kern | für Felder ja |
| `admin` | Statistik-Topics, Remote-Administration per DDS-Request/Reply | nein |

`std-field` und der Feldteil von `std-filter` setzen den generischen Feldzugriff voraus, der upstream in Cyclone entstehen soll (Abschnitt 10).

### 4.3 Was von Cyclone kommt

| Bedarf | Cyclone-Mechanismus |
|---|---|
| Typ der Quelle beschaffen | `dds_create_topic_descriptor(DDS_FIND_SCOPE_GLOBAL, …)` mit TypeLookup |
| Typ zur Laufzeit aus IDL | libidl (Parser und XTypes-Metadaten wie `idlc`), `dds_create_topic_descriptor` |
| Typisiert de- und serialisieren | Cyclones Stream-Code über den Topic-Deskriptor |
| Loop-Schutz | `DDS_IGNORELOCAL_PARTICIPANT` |
| Lebenszyklus, Liveliness, Ownership der Quell-Writer | gespiegelter Writer pro Quell-Writer. Wird er gelöscht, unregistert bzw. disposed Cyclone dessen Instanzen selbst (`WRITER_DATA_LIFECYCLE`) |
| Konfiguration pro Domain | Cyclone-XML |
| Threads, Locks, XML-Parser, Logging | `ddsrt` |

## 5. Typbehandlung

### 5.1 Woher Typen kommen

1. **Von der Quelle:** Hat der Quell-Writer eine TypeInformation, löst Cyclone den Typ per TypeLookup auf.
2. **Vom Nutzer:** Eine IDL-Datei (`<Idl file="…"/>`, ohne Kompilieren) oder ein Plugin, das von `idlc` erzeugte Typen registriert (`dds_router_register_type`). Sie gelten für Writer ohne TypeInformation, deren Typname gleich ist. Weicht er ab, ordnet `<TypeMap>` einem Topic den Typ zu. Hat der Writer eine TypeInformation, wird ein Typ vom Nutzer nur verwendet, wenn die Typ-ID übereinstimmt. Das hilft, wenn niemand auf TypeLookup antwortet.
3. **Sonst opaque.**

Typen anderer Endpoints werden nicht übernommen, auch nicht bei gleichem Namen. Die Verwaltung von Herkunft und Kandidaten wäre teure Speziallogik. Für einen vom Nutzer registrierten Typ reicht der gleiche Name dagegen: Ohne TypeInformation vergleicht auch DDS selbst nur ihn, und der Nutzer hat den Typ ausdrücklich bereitgestellt.

**IDL zur Laufzeit** (`src/core/src/idl.c`): `libidl` parst die Datei und erzeugt dieselben Metadaten, die `idlc` in den Deskriptor schreibt. Daraus macht Cyclone beim Start den Deskriptor. Der Präprozessor steckt dagegen im Programm `idlc` und nicht in der Bibliothek. Der Router kennt deshalb nur `#include`, Include-Guards und `#pragma once`. Alles andere wird mit Datei und Zeile abgelehnt, dafür kann man die Ausgabe von `idlc -E` angeben. Fehler in IDL-Dateien findet schon `--check`.

**Wann der Typ beschafft wird:** Nur wenn er gebraucht wird, denn die Daten warten so lange. Das ist der Fall, wenn

- eine Komponente der Route ihn verlangt (`DDS_ROUTER_NEEDS_TYPE`), oder
- der Quell-Writer Transient-Local mit Key ist. Fehlt dort der Keyhash, ließen sich die Instanzen sonst nicht unterscheiden, und die Daten würden abgelehnt. Antwortet zwei Sekunden lang niemand, leitet der Router ohne Typ weiter.

Der Worker der Kante fragt nach und prüft alle 10 ms, blockiert dabei aber nicht. Ein zusätzlicher Thread ist nicht nötig. Writer mit verschiedenen Typen unter demselben Namen bekommen in diesen Fällen getrennte Bridges.

**Typprüfung:** `dds_router_sample_get` liefert Daten nur, wenn der Deskriptor zum Quell-Writer passt. Hat der eine TypeInformation, müssen die TypeIdentifier gleich sein (Minimal, also das Speicherlayout), sonst der Typname. Das geht ohne TypeLookup, ein Plugin mit eigenen Typen braucht `NEEDS_TYPE` also nicht. Unabhängig davon prüft Cyclone die Daten vor dem Deserialisieren.

**Kein automatisches Hochstufen:** Der Typ wird beim Anlegen einer Bridge bestimmt. Spätere Bridges nutzen neu bekannte Typen von selbst. Bestehende Bridges werden nur beim Reload neu bewertet.

### 5.2 Kanten mit Typbedarf

- **Hat eine Kante eine `NEEDS_TYPE`-Komponente**, entsteht die Bridge erst, wenn der Typ bekannt ist. Bis dahin fließen keine Daten. Das gilt als gezählter und geloggter Zustand „wartet auf Typ“. Damit kann zum Beispiel ein Filter nie ungefiltert durchlassen, ohne dass der Kern dafür eine Pause-Logik braucht.
- **Alle anderen Kanten derselben Quelle** laufen davon unabhängig.
- Ohne das Flag kann eine Komponente den Typ trotzdem nutzen, wenn er da ist (`dds_router_sample_type`, sonst `NULL`). Ein eigenes Flag dafür (`USES_TYPE`) gibt es erst, wenn es jemand braucht.

### 5.3 Opaque-Modus

- Übernimmt den Typnamen aus der Discovery. Ohne TypeInformation matcht DDS über Topic- und Typname.
- Reicht die Payload inklusive Encapsulation-Header (XCDR1/2, Endianness) durch und übernimmt die Data-Representation-QoS der Quelle.
- Bei dispose und unregister werden die Bytes des serialisierten Keys und die Statusbits unverändert weitergereicht.
- Ob ein Topic einen Key hat, erkennt der Router an der RTPS-EntityId des Writers: `0x02` heißt mit Key, `0x03` ohne Key.
- Ein `PID_KEY_HASH` auf der Leitung wird, wenn vorhanden, als Instanz-Identität genutzt und weitergegeben. Die Router-Reader fordern ihn an, Cyclone-Quellen senden ihn dann immer. Der Fall ohne Keyhash betrifft also nur andere Implementierungen.
- Ist ein Typ bekannt, bekommt derselbe Sertype die Key-Funktionen des Typs (Keyhash berechnen, Key-Bytes extrahieren). Es gibt keinen zweiten, typisierten Datenpfad.

| Fall | Verhalten |
|---|---|
| Topic ohne Key | Korrekt |
| Topic mit Key, Keyhash vorhanden | Instanzen sind über den Keyhash unterscheidbar. Einschränkung: Ein Dispose oder Unregister, das nur per Keyhash signalisiert wird, kann bei langen Keys (MD5-Keyhash) nicht an Reader weitergegeben werden, die die serialisierten Key-Bytes brauchen. Das wird geloggt und gezählt |
| Topic mit Key, kein Keyhash, kein Typ | Weiterleiten inklusive dispose/unregister ist korrekt, solange der Puffer reicht: Der Reader-Cache verdrängt nicht pro Instanz. Cyclone selbst braucht trotzdem für jedes Sample eine Instanz, deshalb bekommt jedes eine eigene Ersatznummer. Der Ziel-Writer kann damit keine Historie pro Instanz führen: Er läuft mit `KEEP_ALL`, und eine Quelle mit `TRANSIENT_LOCAL` oder höher wird mit Fehlermeldung abgelehnt. Komponenten, die eine Instanzidentität brauchen (`per="instance"`, `Latest`, Split nach Key), werden für diese Kante abgelehnt |

Die Einstufung „korrekt“ gilt erst, wenn die Abnahmetests aus Abschnitt 13 für den jeweiligen Fall grün sind.

## 6. Routing-Modell

### 6.1 Routen und Kanten

- Domains sind Knoten, Routen sind Kanten. `from` und `to` sind Listen, `<Mesh>` steht für alle Paare in beide Richtungen.
- Jede Route wird in einzelne Kanten (Quelle → Ziel) aufgelöst. Jede Kante hat ihre eigene Pipeline mit eigenen Komponenten-Instanzen.
- **Automatische Routen** entstehen bei der Discovery (Include/Exclude). **Statische Routen** (`<Topic>`) legen Reader und Writer sofort an. Der Typ kommt dann aus `<TypeMap>`.
- **Bidirektional bzw. Mesh** sind nur ohne verändernde Komponenten erlaubt, also nur mit Include/Exclude. Sonst braucht es zwei gerichtete Routen. Eine Prüfung auf Umkehrbarkeit gibt es nicht, und eine solche Route wird beim Laden abgelehnt.
- **Variablen:** `${source.name}`, `${source.id}`, `${target.name}`, `${target.id}`. Der Kern stellt dafür nur die Hilfsfunktion `dds_router_endpoint_expand()` bereit, die Plugins nutzen. Umgebungsvariablen (`${VAR}`, `${VAR:-Standard}`) ersetzt er schon beim Laden.

### 6.2 Bridges: Reader und gespiegelte Writer

- **Reader:** einer pro Kante und Writer-Gruppe. Eine Gruppe sind alle Writer mit gleichem Topic, Typ, Key-Art, Reliability, Durability (volatil oder nicht) und Ownership. Die Partition gehört nicht dazu, der Reader nutzt `*`. Eine Bridge entsteht mit dem ersten Writer ihrer Gruppe und verschwindet nach dem letzten. Die Kanten einer Quelle teilen sich nichts, was der Router verwalten müsste. Die empfangenen Samples teilt Cyclone zwischen den Readern, sie werden nicht kopiert. Eine Quelle sieht dafür pro Kante einen Reader und bekommt von jedem eigene Bestätigungen. Historische Daten beim Matchen erhält jeder Reader einzeln.
- **Writer:** **einer pro Quell-Writer und Kante**, der den Quell-Writer spiegelt. Er übernimmt dessen QoS (danach wirken Overrides aus Plugins), auch Ownership-Strength und `WRITER_DATA_LIFECYCLE`. Verschwindet der Quell-Writer, wird der Spiegel gelöscht. Unregister bzw. Dispose der Instanzen erledigt dann Cyclone. Das kostet mehr Entities, erspart aber jede eigene Logik für Lebenszyklus, Liveliness und Ownership.
- **Quellzuordnung:** Jedes Sample trägt die Writer-GUID seiner Quelle und geht an genau deren Spiegel. Matchen mehrere Router-Reader dieselbe Publikation (ein Best-Effort-Reader matcht auch zuverlässige Writer), leitet nur die Bridge der passenden Gruppe weiter. Die anderen ignorieren und zählen die Kopie.
- **QoS des Quell-Writers:** Der Reader-Cache erfährt nur die Identität des Writers. Partition und QoS liest die Bridge aus `DCPSPublication`. Cyclone trägt einen Writer dort ein, bevor es ihn mit Readern matcht, also sind sie immer vor seinen Daten da. Sie bleiben lesbar, bis die Bridge alle Daten des Writers verarbeitet hat, auch wenn er schon weg ist. Fehlen sie dennoch, wird das Sample verworfen und gezählt, nie der Default-Partition zugeordnet.
- **Zeitpunkt:** Der Spiegel entsteht, sobald der Quell-Writer matcht, nicht erst beim ersten Sample. Zuverlässige Daten hält Cyclone zurück, bis alle dem Router bekannten Ziel-Reader sie bestätigt haben, auch beim Löschen des Spiegels (begrenzt durch Cyclones Linger-Zeit). Reader, die der Router noch nicht kennt, z. B. direkt nach seinem Start, sind Late Joiner. Dasselbe gilt ohne Router.
- **Liveliness:** Bei manueller Liveliness erneuert die Bridge die des Spiegels, solange die Quelle lebt. Eine Erneuerung ohne Daten sieht der Router an der Quelle nicht, nur deren Ausbleiben.
- **Verschwundener Quell-Writer:** Das Löschen des Spiegels wird als Ereignis hinter die noch wartenden Samples dieses Writers in die Queue gestellt. Sonst würde ein altes Sample eine schon abgemeldete Instanz wieder anlegen. Kommt der Writer zurück, bekommt er einen neuen Spiegel, ebenfalls in dieser Reihenfolge. Das gilt auch, wenn er nur seine Liveliness verloren hatte. Dann hat er weiterhin dieselbe GUID.
- **Fan-in:** Würden Spiegel aus verschiedenen Quelldomains im selben Ziel-Topic und derselben Ziel-Partition landen, teilen sie sich die DDS-Instanzen: Eine Instanz hängt an Topic und Key, nicht am Writer. Das ist nur erlaubt, wenn die Route `instances="shared"` setzt. Ohne diese Angabe verweigert der Kern die zweite Bridge mit einer Fehlermeldung. Trennen lassen sich die Quellen über die Konfiguration, z. B. mit `${source.name}` in Topic oder Partition. Eine Key-Umschreibung gibt es nicht.
- **Loop-Schutz:** Alle Router-Endpoints einer Domain gehören zum selben Participant, und alle Router-Reader nutzen `DDS_IGNORELOCAL_PARTICIPANT`. Damit matchen sie die eigenen Writer nicht, und es braucht keine Prüfung pro Sample. Folge: Was der Router in eine Domain hineinschreibt, leitet er von dort nicht weiter. Bei 3 → 4,5 und 4,5 → 9 kommen Daten aus 3 nicht in 9 an, dafür braucht es zusätzlich 3 → 9.
- **Zeitstempel:** Der Quell-Zeitstempel bleibt erhalten, damit `DESTINATION_ORDER BY_SOURCE` am Ziel funktioniert.

### 6.3 Puffer und Threading

- **Jede Kante hat einen begrenzten Puffer und einen Worker.** Der Puffer ist der Reader-Cache der Kante, eine zweite Queue gibt es nicht. Eine langsame oder blockierte Zieldomain hält damit nie andere Kanten auf. Strategie bei Überlauf: `drop-oldest` (Standard) oder `drop-newest`. Drops werden gezählt.
- **Kein `block`:** Dafür müsste der Router Cyclones Empfangs-Thread anhalten, und das träfe alle Topics der Quelldomain.
- **Der Reader-Cache nimmt immer an.** Lehnt er ein Sample ab, stellt Cyclone es je nach internem Pfad endlos erneut zu oder verliert es ohne Meldung. Ist der Eingangspuffer voll, entscheidet deshalb der Cache selbst nach seiner Strategie und zählt die Verluste. Verlorene Writer verwirft er nie, sonst bliebe ihr Spiegel für immer bestehen. `drop-oldest` ist der Standard, weil die letzte Operation jeder Instanz als letzte verdrängt wird.
- **Zuverlässige Quellen werden dadurch nicht gebremst.** Ist der Router dauerhaft zu langsam, gehen Samples verloren, auch bei `RELIABLE` mit `KEEP_ALL`. Das ist am Zähler sichtbar.
- **Komponenten-Instanzen gehören zu genau einer Kante** und werden nur von deren Worker aufgerufen. Plugins brauchen deshalb keine eigene Synchronisierung, und es gibt kein Sessions- oder Thread-Pool-Konzept.
- **Processors** bekommen ihre Daten über dieselben Kanten wie Routen, eine pro Input und Quelldomain. Ein eigener Thread pro Instanz bedient Timer und Liveliness. Ein Lock sorgt dafür, dass die Callbacks nie gleichzeitig laufen. Blockiert ein Output, stehen nur die Inputs dieses Processors.
- **Discovery und `on_endpoint`** laufen ebenfalls auf dem Worker der Kante. Er hat einen einzigen Reader auf `DCPSPublication` für alle Bridges. Ein Reader oder Thread pro Bridge würde bei vielen Topics quadratisch Speicher kosten (siehe [Bericht](spike-report.md)).
- **Preis des gemeinsamen Workers:** Blockiert ein Schreibaufruf, wartet die ganze Kante, also auch ihre anderen Topics. Andere Kanten laufen weiter.

### 6.4 Processors (n Inputs → m Outputs)

Processors sind für alles, was mit Routen nicht geht: Daten verrechnen, neue Daten erzeugen oder den Zeitpunkt des Sendens ändern. Der Kern stellt dafür nur das Gerüst bereit: Inputs, Outputs, einen Timer und Callbacks. Die eigentliche Logik steckt in Plugins.

- **Inputs** wählen Topics per Pattern aus einer oder mehreren Domains aus. Intern ist jeder Input eine normale Kante, die statt in eine Zieldomain in den Processor liefert. Discovery, Typauflösung und Puffer sind damit dieselben.
- **Outputs** haben eine Domain, optional einen Topic-Namen und Transforms, die Topic, Partition und QoS ändern. Transforms, die Samples ansehen, sind dort nicht erlaubt.
- **Weiterleiten** (`dds_router_output_forward`): Wie bei einer Route steht für jeden Quell-Writer ein eigener Writer im Ziel, mit dessen QoS und Lebenszyklus. Das geht ohne Typ.
- **Eigene Daten** (`dds_router_output_write`): Das Plugin legt den Typ mit seinem `idlc`-Deskriptor fest. Dafür gibt es einen Writer pro Output, die TypeInformation wird veröffentlicht.
- **Ereignisse:** Sample, Quell-Writer verloren (letzte Gelegenheit, zurückgehaltene Samples weiterzuleiten, auch beim Beenden), Timer.
- **Keine Ketten:** Was ein Processor schreibt, liest der Router nicht wieder ein, auch nicht in derselben Domain (Loop-Schutz, Abschnitt 6.2).

**Adapter: Datensenken und Datenquellen außerhalb von DDS** (HTTP, MQTT, Datenbank, Datei). Dafür braucht der Kern keine eigene Schnittstelle, ein Adapter ist ein Processor in einem Plugin:

- **Senke (DDS → außen):** ein Processor ohne `Output`. `on_sample` bekommt jedes Sample, serialisiert oder als C-Struct. Es darf nicht auf das Netz warten, denn solange stehen alle Inputs dieses Processors. Das Plugin reicht die Daten deshalb an einen eigenen Thread weiter, der sendet.
- **Quelle (außen → DDS):** ein Processor ohne `Input`. Ein Thread des Plugins empfängt und ruft `dds_router_processor_wake` auf, der Router ruft daraufhin `on_wake` auf, und dort schreibt das Plugin mit `dds_router_output_write`.
- **Wecken:** `dds_router_processor_wake` ist die einzige Funktion, die jeder Thread aufrufen darf. Sie wartet nie auf eine Funktion des Plugins, darf also auch mit gehaltenem Lock des Plugins aufgerufen werden. Mehrere Aufrufe können zu einem `on_wake` zusammenfallen.
- **Starten:** Threads und Verbindungen gehören in `start`. Beim Prüfen der Konfiguration wird es nicht aufgerufen, im Gegensatz zu `create`.
- **Warteschlange:** Der Kern bietet keine an. Was hineingehört (Struktur, JSON, CDR) und was bei Überlauf passiert, hängt vom Plugin ab, und ein Ringpuffer sind wenige Zeilen, siehe Beispiel.
- **Beispiel:** `examples/http_c` mit `HttpSink` und `HttpSource`, auf Basis von libcurl. Ist der Server langsam oder weg, versucht die Senke es weiter und verwirft die ältesten Samples, sobald ihre Warteschlange voll ist. HTTP selbst kommt nie in den Kern.
- **Format:** Ein Plugin mit eigenem Typ baut sein JSON selbst. JSON für beliebige Typen braucht den generischen Feldzugriff (Abschnitt 10).

**`Merge` und `Split` sind keine Processors.** Mit Routen geht beides besser, weil jeder Quell-Writer seinen Spiegel behält und damit Dispose, Unregister, Liveliness und Ownership stimmen. Zusammenführen: `from` mit mehreren Domains und `TopicRename`. Aufteilen: `<Partition unmatched="drop">` mit den gewünschten Partitionen, oder ein eigener Transform, der nach Inhalt verwirft. Siehe `examples/config/merge-split.xml`.

```xml
<Processors>
  <Latest name="pose" period="1s">
    <Input domains="d4,d5" topic="pose"/>
    <Output domain="d9" topic="${source.name}/pose"/>
  </Latest>

  <FleetSummary name="summary" period="1s">
    <Input domains="d4,d5" topic="status"/>
    <Output domain="d9" topic="fleet/summary">
      <Qos><Durability kind="transient_local"/></Qos>
    </Output>
  </FleetSummary>
</Processors>
```

## 7. Konfiguration

### 7.1 Der Kern kennt keine Komponenten-Elemente

Innerhalb von `<Route>` und `<Processors>` steht jedes unbekannte Element für eine Komponente aus der Registry: Der Elementname ist der Komponentenname, Attribute und Kind-Elemente sind ihre Parameter. `<TopicRename …/>` ist also nicht im Kern definiert, sondern eine Komponente aus `std-transforms`. Komponenten aus eigenen Plugins stehen genauso in der Route, z. B. `<SizeLimit bytes="10000"/>` aus `examples/plugin_c`. Namen müssen über alle geladenen Plugins eindeutig sein, sonst lehnt der Router das Laden ab.

Die XSD enthält die Elemente von `std_transforms`. Elemente anderer Plugins kennt sie nicht (XSD 1.0 erlaubt keine Wildcard für denselben Namespace neben `Include`). Diese prüft nur `--check`, denn dabei werden die Plugins geladen und alle Komponenten einmal probeweise angelegt.

### 7.2 Gesamtbeispiel

**Umgesetzt** sind bisher `Plugins`, `Types`, `Domains`, `Processors`, `Route` und `Mesh` mit `Include`/`Exclude` auf Topic-Namen, `queue`, `overflow` und Transform-Komponenten, darunter `TopicRename`, `Partition` und `Qos`. Alles andere lehnt der Router beim Laden mit Datei, Zeile und Namen des Elements ab. Er ignoriert nichts stillschweigend.

```xml
<CycloneDDSRouter xmlns="https://cdds.io/router/config">
  <Domains>
    <Domain name="d3" id="3">
      <CycloneDDS><Domain><General><Interfaces>
        <NetworkInterface name="eth0"/>
      </Interfaces></General></Domain></CycloneDDS>
    </Domain>
    <Domain name="d4" id="4"/>
    <Domain name="d5" id="5"/>
    <Domain name="d9" id="9" config="file://cloud.xml"/>
  </Domains>

  <Plugins>
    <Plugin type="std_transforms"/>                  <!-- lädt router_std_transforms -->
    <Plugin type="std_processors"/>
    <Plugin type="admin"/>
    <Plugin type="fleet" library="/opt/fleet/libfleet_router_plugin.so">
      <Param name="unit">metric</Param>
    </Plugin>
  </Plugins>

  <Types>
    <Idl file="types/legacy.idl"/>                   <!-- relativ zu dieser Datei -->
    <TypeMap topic="legacy/pose" type="legacy::Pose"/>
  </Types>

  <Routes>
    <Route name="fanout" from="d3" to="d4,d5" queue="256" overflow="drop-oldest">
      <Include topic="rt/sensor/*"/>
      <Exclude topic="rt/sensor/debug*"/>
      <Qos><History kind="keep_last" depth="1"/></Qos>
    </Route>

    <Route name="fanin" from="d4,d5" to="d9">
      <Include topic="rt/*"/>
      <TopicRename match="rt/*" replace="${source.name}/rt/\1"/>
      <Partition>
        <Map from="" to="default"/>
        <Prefix>${source.name}/</Prefix>
      </Partition>
      <Qos><Reliability kind="best_effort"/></Qos>
      <RateLimit hz="10"/>
      <UnitConv/>                                      <!-- aus dem Plugin fleet -->
    </Route>

    <Route name="config" from="d9" to="d4,d5">
      <Topic name="fleet/config" type="fleet::Config"/>   <!-- statische Route -->
      <Qos><Durability kind="transient_local"/></Qos>
    </Route>

    <Mesh name="sites" domains="d4,d5,d9">
      <Include topic="status/*"/>
    </Mesh>
  </Routes>

  <Admin domain="d9" topic-prefix="router/${HOSTNAME}" statistics-period="5s"/>
</CycloneDDSRouter>
```

- Die Reihenfolge der Komponenten in einer Route entspricht der Reihenfolge in der Pipeline.
- **Muster statt Regex:** `match` und `from` nutzen dieselben Muster wie `Include` (`*`, `?`), `\1` bis `\9` stehen für das, was der jeweilige `*` erfasst hat. Regex gibt es nicht in allen C-Laufzeiten (Windows) und käme nur mit eigenem Code oder einer weiteren Abhängigkeit. Reicht das Muster nicht, kann ein Plugin es übernehmen.
- Eine Komponente, die etwas verändert (`DDS_ROUTER_MODIFIES`), ist in `<Mesh>` nicht erlaubt.
- **Laden wie bei Cyclone, aber per Parameter:** Die Konfiguration kommt nur über die Kommandozeile, `cyclonedds-router -c <quelle>`, keine Umgebungsvariable. `-c` darf mehrfach angegeben werden und nimmt wie `CYCLONEDDS_URI` Dateien (`file://…` oder Pfad) oder Inline-XML an. Mehrere Quellen werden in der angegebenen Reihenfolge zusammengeführt, `${VAR}` wird wie bei Cyclone expandiert.
- Die Cyclone-Konfiguration einer Domain wird unverändert übernommen (inline als `<CycloneDDS>` oder per `config="…"`), es gibt keine eigene Syntax für Netzwerk- oder Discovery-Einstellungen.
- `CYCLONEDDS_URI` wirkt auf den Router nicht. Variablen in Attributen des Routers haben Cyclones Syntax (`${NAME}`, `${NAME:-Standard}`). In der eingebetteten Cyclone-Konfiguration löst Cyclone sie selbst auf.
- Ohne `Include` leitet eine Route alle Topics weiter. `Exclude` hat Vorrang.
- Eine Route, bei der eine Domain Quelle und Ziel ist, wird abgelehnt. Dafür gibt es `<Mesh>`.
- Passt ein Topic auf mehrere Routen zwischen denselben Domains, leitet es jede davon weiter.
- Die XSD des Kerns liegt unter `etc/cyclonedds-router.xsd`.
- `<Admin>` ist die Konfiguration des `admin`-Plugins.

## 8. Plugin-API

**Umgesetzt** sind Laden, Registry, Transform-Komponenten, Parameter, Typen und der Zugriff auf Endpoints und Samples, serialisiert und als C-Struktur. Verbindlich ist der Header `dds/router/plugin.h`. `DDS_ROUTER_ABI_VERSION` ist 0, bis die Schnittstelle eingefroren wird. Die folgenden Abschnitte zeigen den geplanten Endzustand. Processors sind ebenfalls umgesetzt (Abschnitt 8.3). Abweichungen, die sich beim Umsetzen ergeben haben:

- Es gibt nur `PASS` und `DROP`. Dass etwas geändert wurde, weiß der Kern durch `set_cdr`.
- Partitionen werden über das QoS-Objekt geändert (`dds_router_endpoint_qos`), eigene Funktionen dafür wären doppelt.
- Pro Kante gibt es eine Instanz jeder Komponente, die nur deren Worker benutzt. Plugins brauchen dafür keine Locks.
- `sample_get` und `sample_set` ersetzen `sample_as`, `sample_as_mut` und `commit`: Das Plugin kopiert die Struktur, ändert die Kopie und setzt sie. Das braucht weniger Regeln.
- Der Key darf sich nicht ändern, sonst passen spätere Dispose-Operationen nicht mehr. `sample_set` prüft das, `set_cdr` kann es ohne Typ nicht.

### 8.1 Einstieg und Registry (`dds/router/plugin.h`)

```c
#define DDS_ROUTER_ABI_VERSION 1

/* Einstiegsfunktion, Name abgeleitet aus <Plugin type="fleet">: */
DDS_EXPORT dds_return_t fleet_create_router_plugin(dds_router_registry_t *reg,
                                                   uint32_t router_abi_version,
                                                   const dds_router_params_t *plugin_params);

/* in der Implementierung: */
dds_router_register_transform(reg, "unit_conv", &unit_conv_ops, sizeof unit_conv_ops);
dds_router_register_processor(reg, "summary",   &summary_ops,   sizeof summary_ops);
dds_router_register_type     (reg, &fleet_Summary_desc);   /* idlc-Deskriptor */
```

- **Laden wie PSMX in Cyclone:** `<Plugin type="x" library="…"/>`. Ohne `library` wird `router_x` geladen (wie `psmx_<type>` bei Cyclone), die Einstiegsfunktion heißt `x_create_router_plugin` (wie `<type>_create_psmx`). `type` muss ein gültiger C-Bezeichner sein.
- Jede Ops-Struktur wird mit ihrer Größe übergeben. So lässt sich die ABI später erweitern, ohne alte Plugins zu brechen.
- Ein reines Types-Plugin ruft nur `dds_router_register_type` auf.
- Die ABI v1 wird erst nach dem Datenpfad-Spike festgeschrieben (Abschnitt 12), weil Sample-Modell und Statusbits von dessen Ergebnis abhängen.

### 8.2 Transform-Komponente

```c
typedef enum { DDS_ROUTER_PASS, DDS_ROUTER_MODIFIED, DDS_ROUTER_DROP } dds_router_verdict_t;

#define DDS_ROUTER_NEEDS_TYPE      (1u << 0)  /* Kante erst anlegen, wenn der Typ bekannt ist */
#define DDS_ROUTER_USES_TYPE       (1u << 1)  /* nutzt den Typ, wenn vorhanden */
#define DDS_ROUTER_NEEDS_INSTANCE  (1u << 2)  /* braucht Instanzidentität (Key, Keyhash oder Typ) */
#define DDS_ROUTER_MODIFIES        (1u << 3)  /* verändert Daten oder Endpoints, nicht in bidirektionalen Routen */

typedef struct dds_router_transform_ops {
  uint32_t flags;
  dds_return_t (*create)(const dds_router_params_t *params, void **state);
  void         (*destroy)(void *state);
  dds_router_verdict_t (*on_endpoint)(void *state, dds_router_endpoint_t *ep); /* Control Plane */
  dds_router_verdict_t (*on_sample)(void *state, dds_router_sample_t *s);      /* Data Plane, optional */
} dds_router_transform_ops_t;
```

Aus diesen Flags leitet der Kern alles ab, was er beim Laden und beim Anlegen von Kanten prüft. Wissen über einzelne Komponenten braucht er nicht.

### 8.3 Processor-Komponente

Umgesetzt, verbindlich ist der Header. In Kürze:

```c
typedef struct dds_router_processor_ops {
  uint32_t flags;
  dds_return_t (*create) (const dds_router_params_t *params, dds_router_processor_t *processor, void **state);
  void (*destroy) (void *state);
  void (*on_sample) (void *state, const dds_router_input_t *input, dds_router_sample_t *sample);
  void (*on_source_lost) (void *state, const dds_router_input_t *input, dds_instance_handle_t writer);
  void (*on_timer) (void *state);
  dds_return_t (*start) (void *state);
  void (*on_wake) (void *state);
} dds_router_processor_ops_t;
```

Abweichungen vom ersten Entwurf:

- `on_source_lost` ersetzt `on_input_enabled` und `on_input_disabled`: Ein Processor muss wissen, wessen Daten nicht mehr gelten, nicht nur, ob ein Input noch irgendeinen Writer hat.
- Es gibt einen periodischen Timer pro Instanz. Wer mehrere braucht, zählt selbst.
- `dds_router_output_write` mit Status ersetzt `write_typed`, `dispose` und `unregister`.
- `dds_router_sample_copy` ersetzt `ref`/`unref`. Die serialisierten Daten werden geteilt.

Eine Lesefunktion für Caches (z. B. für Joins) gibt es im Kern nicht. Ein Processor hält sich die Samples, die er braucht, selbst als Kopie. `examples/aggregate_c` zeigt eine Aggregation.

### 8.4 Gemeinsame Accessoren

```c
/* Kontext */
const char  *dds_router_endpoint_source_domain(const dds_router_endpoint_t *);
const char  *dds_router_endpoint_target_domain(const dds_router_endpoint_t *);
const char  *dds_router_sample_source_domain(const dds_router_sample_t *);
dds_return_t dds_router_expand(const dds_router_endpoint_t *, const char *in, char **out); /* ${…}-Variablen */

/* Endpoint */
const char  *dds_router_endpoint_get_topic(const dds_router_endpoint_t *);
dds_return_t dds_router_endpoint_set_topic(dds_router_endpoint_t *, const char *);
dds_return_t dds_router_endpoint_get_partitions(const dds_router_endpoint_t *, uint32_t *n, char ***ps);
dds_return_t dds_router_endpoint_set_partitions(dds_router_endpoint_t *, uint32_t n, const char **ps);
dds_qos_t   *dds_router_endpoint_qos(dds_router_endpoint_t *);

/* Sample: Status und Quelle */
uint32_t     dds_router_sample_status(const dds_router_sample_t *);   /* Bits: DATA | DISPOSE | UNREGISTER, kombinierbar */
dds_time_t   dds_router_sample_source_timestamp(const dds_router_sample_t *);
dds_return_t dds_router_sample_writer_guid(const dds_router_sample_t *, dds_guid_t *guid);
dds_return_t dds_router_sample_source_partitions(const dds_router_sample_t *, uint32_t *n, const char *const **ps);
dds_return_t dds_router_sample_instance_id(const dds_router_sample_t *, dds_router_instance_id_t *id);
             /* DDS_RETCODE_UNSUPPORTED, wenn weder Key noch Keyhash noch Typ bekannt sind */

/* Sample: Typ und Inhalt */
bool         dds_router_sample_has_type(const dds_router_sample_t *);
const char  *dds_router_sample_type_name(const dds_router_sample_t *);
dds_return_t dds_router_sample_get_cdr(const dds_router_sample_t *, const void **buf, size_t *sz);
dds_return_t dds_router_sample_set_cdr(dds_router_sample_t *, const void *buf, size_t sz);
dds_return_t dds_router_sample_get   (dds_router_sample_t *, const dds_topic_descriptor_t *, const void **data);
dds_return_t dds_router_sample_set   (dds_router_sample_t *, const dds_topic_descriptor_t *, const void *data);

/* Sample: Lebensdauer */
dds_router_sample_t *dds_router_sample_copy (const dds_router_sample_t *);
void                 dds_router_sample_free (dds_router_sample_t *);
```

- **Statusbits statt einer exklusiven Sample-Art:** Kombinierte Operationen wie Write-Dispose bleiben erhalten.
- **Geteilte Daten nur lesend:** `sample_get` liefert einen `const`-Zeiger auf die einmal dekodierten Daten. Zum Ändern kopiert das Plugin die Struktur und übergibt sie an `sample_set`. De- und Serialisieren übernimmt Cyclones Stream-Code.
- **Konsistenz:** `sample_set` und `set_cdr` ersetzen die Daten nur für diese Kante und machen vorher dekodierte ungültig.
- **Lebensdauer:** Ein Sample ist nur während des Callbacks gültig. Wer es länger braucht, legt mit `sample_copy` eine Kopie an und gibt sie frei, spätestens in `destroy`. Die serialisierten Daten werden geteilt.
- **Typprüfung:** siehe 5.1.
- **Feldzugriff** über Feldpfade bietet der Kern nicht an. Den soll Cyclone bereitstellen (Abschnitt 10), Plugins nutzen ihn dann direkt.

### 8.5 Nutzung aus anderen Sprachen

Es gibt nur die C-API, einen offiziellen C++-Wrapper liefern wir nicht. Die API ist so gebaut, dass man sie problemlos aus C++ (oder jeder Sprache mit C-FFI) benutzen kann:

- Alle Header haben `extern "C"`-Guards und kompilieren als C und als C++.
- Die Schnittstelle besteht nur aus C-Typen, undurchsichtigen Handles und Funktionszeigern.
- Wer in C++ schreibt, muss Exceptions selbst abfangen, bevor sie die ABI-Grenze erreichen.
- Ein CI-Test kompiliert die öffentlichen Header zusätzlich als C++.

### 8.6 Plugins bauen

```cmake
find_package(CycloneDDS-Router REQUIRED)
idlc_generate(TARGET fleet_types FILES Fleet.idl)
cyclonedds_router_add_plugin(fleet SOURCES fleet.c LINK fleet_types)  # baut router_fleet
```

Der Helfer setzt den Bibliotheksnamen `router_<type>`. Mit `<Plugin type="fleet"/>` ist das Plugin ohne Pfadangabe ladbar, wenn es im Suchpfad oder neben der Bibliothek des Routers liegt.

## 9. Betrieb

- **Statistik:** Der Kern zählt pro Kante und Komponente Durchsatz, Drops, Opaque-Anteil, Kanten im Zustand „wartet auf Typ“ und abgelehnte Bridges. Ausgegeben wird das über das `admin`-Plugin.
- **Remote-Administration:** im `admin`-Plugin. Der Kern bietet dafür nur Hooks: Reload auslösen, Routen aktivieren oder deaktivieren, Status lesen.
- **Hot-Reload:** im Kern. Die neue Konfiguration wird mit der laufenden verglichen, nur betroffene Routen werden neu aufgebaut.
- **DDS Security:** Jede Domain kann ihre eigene Security-Konfiguration haben. Eine Route von einer gesicherten in eine ungesicherte Domain wird abgelehnt, wenn sie nicht `allow-insecure-target="true"` setzt.
- **Mehrere Router-Prozesse:** Router-Participants tragen eine Markierung in `USER_DATA`. Mit `<IgnoreRouters/>` ignoriert ein Router die Endpoints anderer Router. Hop-Anzahl und Zyklusprüfung sind vorerst nicht vorgesehen.

## 10. Beiträge zu Cyclone

Was allgemein nützlich ist, soll in Cyclone entstehen und nicht im Router. Bis ein Beitrag verfügbar ist, gibt es im Router höchstens eine dünne Übergangslösung.

| Beitrag | Nutzen über den Router hinaus | Übergang im Router |
|---|---|---|
| **Reader, der jede Operation liefert** (Option oder stabile öffentliche RHC-Schnittstelle) | Recorder, Bridges, Logging-Werkzeuge | Eigener RHC über `dds_create_reader_rhc`, möglichst dünn |
| **Keyhash für eigene Sertypes:** `ddsi_serdata_keyhash_from_fragchain` exportieren. Einem Sertype erlauben, keinen Keyhash zu liefern | alle eigenen Sertypes (z. B. Bindings für andere Sprachen) | Offset direkt aus `ddsi_rdata` lesen (Struktur ist im installierten Header). Ist der Key unbekannt, wird die Ersatznummer gesendet |
| **Im Header deklarierte Funktionen exportieren:** `ddsrt_dlopen`, `ddsrt_expand_vars` | Plugins und Werkzeuge außerhalb von Cyclone | Kleine eigene Funktionen |
| **Generischer Feldzugriff bzw. DynamicData in C** über das TypeObject | Werkzeuge, Bindings, Content-Filter | Keiner. `std-field` und Feldfilter warten darauf, Plugins können solange typisiert über `sample_get` arbeiten |
| **Topic-Deskriptor aus IDL zur Laufzeit** als Bibliotheksfunktion, mit dem Präprozessor von `idlc` | Werkzeuge, Bindings für Skriptsprachen | `idl.c`: Metadaten von libidl, `#include` und Include-Guards selbst behandelt, Deskriptor über ein kurzlebiges Topic |

## 11. Repository-Struktur

```
cyclonedds-router/
├── CMakeLists.txt
├── package.xml
├── LICENSE / NOTICE.md / CONTRIBUTING.md
├── cmake/                      # CycloneDDS-RouterConfig.cmake, cyclonedds_router_add_plugin()
├── src/
│   ├── core/                   # libcyclonedds-router
│   │   ├── include/dds/router/{router.h,plugin.h,export.h}
│   │   └── src/{config,domain,discovery,bridge,reader_cache,opaque_sertype,
│   │            type_resolver,pipeline,processor_host,plugin_loader,stats}.c
│   ├── plugins/
│   │   ├── std_transforms/
│   │   ├── std_processors/
│   │   ├── std_field/          # sobald der Feldzugriff in Cyclone verfügbar ist
│   │   ├── std_filter/
│   │   └── admin/
│   └── tool/                   # cyclonedds-router (main.c)
├── etc/cyclonedds-router.xsd   # nur Kern-Elemente, Plugins liefern Fragmente
├── examples/{config/, plugin_c/, aggregate_c/, http_c/}
├── tests/                      # CUnit + ctest, Integrationstests mit mehreren Domains
└── docs/                       # Sphinx
```

## 12. Roadmap

**Schritt 0: Datenpfad-Spike** (vor allem anderen)
- Inhalt:
  - Reader-Cache über `dds_create_reader_rhc`
  - Opaque-Sertype (mit und ohne Key-Funktionen eines Typs)
  - ein Participant pro Domain mit `ignorelocal`
  - gespiegelter Writer pro Quell-Writer, Weiterleitung über `dds_forwardcdr`
  - Puffer und Worker pro Kante
- Abnahme: Die Tests T1 bis T4 aus Abschnitt 13 müssen grün sein.
- Ergebnis: Statusbits, Sample-Modell und Pufferverhalten sind festgelegt, und die Zahl der Entities bei der Spiegelung pro Writer ist gemessen. Erst danach werden Sample-API und ABI festgeschrieben.
- Parallel: Die Beiträge aus Abschnitt 10 mit dem Cyclone-Projekt abstimmen.

**MVP**
1. CMake-Gerüst, Core-Library, CLI, Laden und Validieren der XML-Konfiguration (Komponenten-Flags, Bidirektional nur ohne `MODIFIES`, Security-Policy)
2. Domains, Discovery, Bridges mit Loop-Schutz und Quellzuordnung
3. Datenpfad aus dem Spike, Fan-in-Regel (`instances="shared"`)
4. Typauflösung über TypeInfo und TypeLookup, Opaque als Rückfall, Kanten mit `NEEDS_TYPE`
5. n:m-Routen (Fan-out, Fan-in, Mesh), Include/Exclude
6. Plugin-ABI v1, Loader, `std-transforms` (`TopicRename`, `Partition`, `Qos`), Beispiel-Plugin in C

**Phase 2**
- Typen vom Nutzer: `<TypeMap>`, IDL zur Laufzeit, Types-Plugins, typisierter Zugriff mit Typprüfung
- Processor-Host und `Latest` (umgesetzt), `RateLimit`
- Adapter für Datensenken und -quellen außerhalb von DDS, Beispiel HTTP
- Statische Routen
- Hot-Reload, `admin`-Plugin mit Statistik

**Phase 3**
- `std-field`, `std-filter` mit Feldern (sobald der Feldzugriff in Cyclone verfügbar ist), `Aggregate`, `Join`
- Remote-Administration
- `<IgnoreRouters/>`

**Später**
- Bedarfsgesteuertes Anlegen von Writern (`on-demand`)
- Weitere Backends (z. B. Datei für Record/Replay)

## 13. Abnahmetests

Die Tests stammen überwiegend aus dem [Review](architecture-review.md) und laufen als Integrationstests mit mehreren Domains in der CI. T1 bis T4 sind die Abnahme für den Datenpfad-Spike.

| Test | Szenario | Erwartung |
|---|---|---|
| T1 Lifecycle | Router-Worker pausieren. Dann bei zuverlässiger Übertragung write → dispose → write für denselben Key, außerdem Write-Dispose und Unregister einspeisen | Am Eingang und vor dem Schreiben stimmen Key, Statusbits, Reihenfolge und Quell-Zeitstempel überein. Ein Ziel-Reader sieht den korrekten Endzustand, `BY_SOURCE` funktioniert |
| T2 Instanzen | `KEEP_LAST(1)`: A1, B1, A2, Dispose(B), mit und ohne Inline-Keyhash. Zusätzlich ein Dispose nur per Hash mit langem Key | Am Eingang wird keine Instanz verdrängt. Live-Reader und spät beitretender Reader werden getrennt ausgewertet. Die Einschränkung beim MD5-Keyhash wird gezählt. Bei vollem Puffer ist das konfigurierte Verhalten messbar. Am Ausgang kommen alle vier Operationen an, am Ziel ist A mit A2 aktiv und B disposed. Mit vielen wechselnden Keys ohne Keyhash wächst der Speicher nach dem Leeren nicht. `TRANSIENT_LOCAL` ohne Keyhash und Typ wird abgelehnt |
| T3 Rückkopplung | In A und B je ein externer Writer, beide gematcht. Genau ein Sample in A senden. Danach mit drei Domains im Mesh wiederholen | Das Sample kommt in B genau einmal an, in A gibt es keine Kopie. Die Schreibzähler bleiben danach ohne neue Eingaben stehen |
| T4 Backpressure | Fan-out auf zwei Kanten, eine Zieldomain wird künstlich gebremst | Die schnelle Kante wird nicht verzögert. Die langsame verwirft nach ihrer Strategie und zählt die Drops. Wird ein Schreibaufruf auf der einen Kante festgehalten, kommen auf der anderen alle danach gesendeten Samples in Reihenfolge an. Bei vollem Eingangspuffer gibt es keine Duplikate |
| T5 Typprüfung | Quelle ohne TypeInformation, in einer anderen Domain ein gleichnamiger, inkompatibler Typ | Der Typ aus der anderen Domain wird nicht verwendet. Ein von einem Plugin registrierter Typ gilt |
| T6 Quellzuordnung und Fan-in | Überlappende Partitionen und Wildcards. Fan-in aus zwei Quellen ins selbe Topic und dieselbe Partition, mit und ohne `instances="shared"` | Pro Kante kommt nur eine Kopie an. Ohne `shared` wird die zweite Bridge mit Fehlermeldung verweigert. Mit sofort gelöschtem Writer landet nichts auf einer falschen Kante |
| T7 Kante mit Typbedarf | TypeLookup verzögern. Ein ausgeschlossenes Sample geht an eine Kante mit `NEEDS_TYPE`-Filter und an eine reine Opaque-Kante | Nur die Opaque-Kante gibt es aus. Die Filter-Kante entsteht nach der Typauflösung, und der Filter greift |
| T8 Geteilte Samples | Im Fan-out ändert eine Kante das Sample per `sample_set`. Ein Processor hält Kopien von Samples und wird abgeschaltet | Die andere Kante ist byteweise gleich dem Original. AddressSanitizer meldet keine Fehler |
| T9 Konfigurationsregeln | Bidirektionale Route mit einer `MODIFIES`-Komponente, `NEEDS_INSTANCE`-Komponente auf einem Topic ohne Key, Route in eine ungesicherte Domain | Alle drei werden beim Laden bzw. beim Anlegen der Bridge mit Routenname und Grund abgelehnt |
| T10 Quell-Writer | Ein Quell-Writer mit registrierten Instanzen verschwindet bzw. verliert seine Liveliness | Der Spiegel wird gelöscht, die Instanzen am Ziel werden gemäß `WRITER_DATA_LIFECYCLE` der Quelle unregistert bzw. disposed. Mit angehaltenem Ausgang reaktiviert danach kein altes Sample die Instanz. Schreiben zwei Quell-Writer denselben Key, bleibt die Registrierung des zweiten bestehen |

## 14. Offene Punkte

| Punkt | Stand |
|---|---|
| XML oder YAML | Empfehlung XML (Ökosystem, Cyclone-Config lässt sich einbetten) |
| Mindestversion Cyclone | Aktuelle Release-Linie (TypeInfo, TypeLookup, Dynamic Types, `dds_forwardcdr`) |
| Name des Executables | `cyclonedds-router`, um Verwechslung mit eProsimas `ddsrouter` zu vermeiden |
| Gleiche Domain-ID in zwei Netzen | Cyclone erlaubt jede Domain-ID pro Prozess nur einmal. Lösung oder dokumentierte Einschränkung? |
| Entities bei der Spiegelung pro Writer | Gemessen, trägt: rund 19 kB pro Topic mit einem Writer, bis 1000 Topics konstant ([Bericht](spike-report.md)). Nicht gemessen ist die Last für die Discovery der anderen Teilnehmer |
| Writer mit Wildcard-Partition | Cyclone matcht zwei Wildcards nicht miteinander. Ein Writer, dessen Partitionen alle Wildcards enthalten, wird vom Reader mit `*` nicht erfasst und nicht weitergeleitet |
| Kurzlebige Writer | Der erste Writer einer Gruppe löst erst das Anlegen der Bridge aus. Verschwindet er sofort wieder, können seine Daten verloren gehen |
| TypeInformation am Ziel | Der Opaque-Sertype veröffentlicht noch keine TypeInformation. Ziel-Reader matchen über den Typnamen, mit `force_type_validation` gar nicht. Der Type Resolver liefert, was dafür nötig ist. Dafür müsste der Router aber jeden Typ auflösen, nicht nur die gebrauchten. Zu klären, ob als Option |
| QoS-Änderungen der Quelle | Ändert ein Quell-Writer seine QoS zur Laufzeit (z. B. Ownership-Strength), behält der Spiegel die alte. Zu klären: übernehmen oder Spiegel neu anlegen |
| Blockieren beim Löschen | Bestätigt ein Ziel-Reader nicht, blockiert das Löschen jedes Spiegels den Worker bis zur Linger-Zeit (Standard 1 s). Bei vielen gleichzeitig verschwindenden Writern summiert sich das |
| Beenden bei blockiertem Ziel | Hängt der Worker in einem Schreibaufruf, wartet das Beenden bis zur `max_blocking_time` der Quelle, die der Spiegel übernimmt. Zu klären, ob der Router sie begrenzen soll |
| Restliche Lebensdauer | Der Reader-Cache verwirft Samples mit abgelaufenem `LIFESPAN`. Beim Ziel-Writer beginnt sie aber neu zu laufen. Zu klären, ob die Zeit im Router abgezogen werden soll |
| Dispose bei Feldfiltern | Ein Dispose enthält nur den Key, ein Filter auf andere Felder kann ihn nicht auswerten. Es braucht pro Kante eine Regel, z. B. ihn weiterzuleiten, wenn die Instanz vorher durchgelassen wurde. Zu klären vor `std-filter` und dem Split nach Feldern |
| Keyhash bei Verschlüsselung | Verlangt DDS Security einen MD5-Keyhash, ist der des Opaque-Sertypes stabil, aber nicht der spezifizierte. Ohne Typ ist nicht bekannt, ob er schon ein Hash ist |
| Upstream-Beiträge | Abstimmung mit dem Cyclone-Projekt zu den Punkten aus Abschnitt 10 |
| XSD-Fragmente aus Plugins | Wie werden die Fragmente der Plugins mit der XSD des Kerns zusammengeführt (Namespaces pro Plugin, `xs:any` mit Prüfung)? |
| TypeInfo bei `rmw_cyclonedds` (ROS 2) | Zu prüfen |

## 15. Vergleich mit anderen DDS-Routern

Stand der Recherche: 2026-12. Einträge mit „?“ sind nicht verifiziert und vor einer Veröffentlichung zu prüfen.

| | **cyclonedds-router** (geplant) | **RTI Routing Service** | **eProsima DDS Router** | **zenoh-bridge-dds / -ros2dds** | **ROS 2 domain_bridge** |
|---|---|---|---|---|---|
| Lizenz | EPL-2.0 / BSD-3 | kommerziell (Connext) | Apache-2.0 | EPL-2.0 / Apache-2.0 | Apache-2.0 |
| Sprache | C | C/C++ | C++ | Rust (nutzt Cyclone intern) | C++ |
| Prinzip | DDS ↔ DDS direkt, kleiner Kern + Plugins | DDS ↔ DDS/andere (Adapter) | DDS ↔ DDS direkt | DDS → Zenoh → DDS | ROS-Topic ↔ ROS-Topic |
| Internes Datenmodell | serialisiert, Typ optional | DynamicData, Typ nötig | serialisiert, typagnostisch | rohes CDR | ROS serialisiert |
| Typen beschaffen | TypeInfo/Lookup, IDL zur Laufzeit, Types-Plugin | TypeObject, XML-Typen | nicht nötig | nicht nötig | ROS-Typsupport |
| Ohne Typinfo weiterleiten | ja (Opaque) | nein, Route wartet ? | ja | ja | – |
| Topic umbenennen | ja, Regex + Variablen | ja | nein ? | Präfix/Scope | ja |
| Partition umschreiben | ja | ja | nur pro Topic festlegen ? | nein | – |
| QoS-Override | ja | ja | ja | eingeschränkt | ja |
| Feldtransformation per Konfiguration | ja, Plugin (Phase 3) | ja (Field Transformation) | nein | nein | nein |
| Transform-Plugins | C-API | C/C++ | nein | nein | nein |
| Processors n→m (Aggregation, Split, Join) | ja, Plugins | ja | nein | nein | nein |
| Nicht-DDS-Anbindung | ja, als Plugin | ja (Adapter) | nein | ja (über Zenoh) | nein |
| n:m / Mesh | ja | ja | ja (alle an alle) | über das Zenoh-Netz | 1:1 pro Bridge |
| WAN / NAT | über Cyclone-Config | ja | ja | Kernstärke | nein |
| Threading | Worker pro Kante | Sessions, konfigurierbar | intern | intern | nein |
| Hot-Reload, Monitoring, Remote-Admin | ja (Phase 2/3, Admin als Plugin) | ja | ja | Admin-Space | nein |

### Positionierung

- **Funktional mit RTI gleichziehen**, aber offen (EPL/BSD), nativ auf Cyclone und mit kleinem Kern. Die Funktionen kommen als mitgelieferte Plugins.
- **Über RTI hinaus:**
  - Opaque-Rückfall für Systeme mit anderen Herstellern oder alten Teilnehmern
  - IDL direkt zur Laufzeit statt Konvertierung nach XML
  - Variablen in Mappings
  - n:m als Normalfall
- **Bewusst nicht im Kern:** WAN/NAT-Traversal und andere Protokolle. Protokolle lassen sich als Plugin anbinden (Abschnitt 6.4). Für WAN gibt es Zenoh im selben Ökosystem. Die Doku sollte zeigen, wie man beides kombiniert.
