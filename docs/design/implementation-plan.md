# Cyclone DDS Router – Implementierungsplan

Stand 2026-12-20 · Grundlage: [Architektur](architecture.md) · [Review](architecture-review.md) · [Zweites Review](architecture-review-2.md)

## 1. Rahmen

- **Basis:** Cyclone DDS **11.1.0**, dieselbe Version, gegen die das Review geprüft hat. Es wird aus dem Quellcode gebaut (lokal unter `.deps/`, nicht eingecheckt) und per `CMAKE_PREFIX_PATH` gefunden, so wie bei den anderen Cyclone-Repositories.
- **In den Headern von 11.1.0 vorhanden** (geprüft):
  - `dds_create_reader_rhc` sowie `struct dds_rhc_ops` und `ddsi_rhc_ops`. Der Store-Callback bekommt Writer-Info (GUID, Ownership, Auto-Dispose) und Serdata. `unregister_wr` meldet, dass ein Writer weg ist.
  - `dds_forwardcdr`, `dds_takecdr`
  - `dds_create_topic_sertype`
  - `dds_find_topic(scope, participant, name, type_info, timeout)`
  - `dds_create_topic_descriptor`
  - `DDS_IGNORELOCAL_PARTICIPANT`
- **Exportierte Symbole** einer normalen Installation (geprüft mit `nm` an einem Build von 11.1.0):
  - vorhanden: alle oben genannten Funktionen, `ddsi_sertype_*`, `ddsi_serdata_init`, `ddsi_tkmap_lookup_instance_ref`, der XML-Parser `ddsrt_xmlp_*`
  - **nicht exportiert:** `ddsrt_dlopen`/`ddsrt_dlsym`, `ddsrt_expand_vars`, `ddsi_tkmap_instance_ref`, `dds_rhc_default_new`
- **Größen** der Arbeitspakete sind relativ: S (klein), M (mittel), L (groß). Zeitangaben enthält der Plan bewusst nicht.
- **Definition of Done für jedes Arbeitspaket:**
  - Code mit Tests in der CI grün (Linux und macOS, mit ASan/UBSan)
  - öffentliche Header als C und C++ kompilierbar
  - Doku zum Arbeitspaket aktualisiert
  - die betroffenen Abnahmetests aus Abschnitt 13 der Architektur grün

## 2. Überblick

```
Phase 0  Gerüst + Test-Harness
   │
Phase 1  Datenpfad-Spike ──▶ Gate G1 (T1–T4, Entscheidungen) ──┐
   │                                                            │  parallel:
Phase 2  MVP (Release 11.1.0)                                   │  Upstream-Track
   │                                                            │  mit Cyclone
Phase 3  Typen vom Nutzer, Processors, Admin                    │
   │                                                            │
Phase 4  Feldzugriff-Plugins, Remote-Admin       ◀──────────────┘  (wartet auf Feldzugriff)
```

## 3. Phase 0: Gerüst und Test-Harness

| AP | Inhalt | Ergebnis | Größe |
|---|---|---|---|
| 0.1 Repository-Gerüst | Top-Level-`CMakeLists.txt` mit `find_package(CycloneDDS 11.1)`, Optionen (`BUILD_TESTING`, `WERROR`, `SANITIZER`, benannt wie in Cyclone), `cmake/`-Helfer, `package.xml`, LICENSE (EPL-2.0 OR BSD-3-Clause), NOTICE.md, CONTRIBUTING.md. Keine `.clang-format`, weil Cyclone selbst keine hat | Leeres Projekt baut und installiert | S |
| 0.2 CI | GitHub Actions: Cyclone 11.1.0 bauen und cachen, Router bauen, ctest ausführen. Matrix Linux und macOS, Windows ab Phase 2. Jobs für Sanitizer und Header-als-C++ | Grüner Pipeline-Lauf auf einem leeren Test | S |
| 0.3 Test-Harness | Kleine Testbibliothek: mehrere Domains in einem Prozess mit eindeutigen IDs und nur über Loopback, Testtypen per `idlc` (mit/ohne Key, langer Key, mit/ohne TypeInfo), Helfer für Writer/Reader, Warten mit Timeout, Ereignisfolgen vergleichen | Grundlage für alle Abnahmetests | M |

**Stand:** Umgesetzt. Die CI-Konfiguration ist geschrieben, lief aber noch nicht auf GitHub.

- **Domains im Test:** Jeder Participant bekommt eine eigene Cyclone-Domain, gemeinsame „Wire-Domains“ entstehen über `ExternalDomainId`. So läuft alles in einem Prozess und trotzdem über echtes RTPS. Ein Domain-Tag mit der Prozess-ID trennt parallel laufende Tests.
- **Testframework:** Cyclone installiert sein `ucunit` nicht, deshalb liegt eine Kopie in `src/ucunit` und `cmake/Modules`.
- **Thread-Sanitizer:** Braucht ein damit gebautes Cyclone. Races, deren Zugriff in Cyclone selbst liegt, sind in `tests/tsan.supp` ausgeblendet, Races im Router-Code werden gemeldet.

Das Test-Harness ist kein Nebenprodukt. Jeder spätere Test hängt daran, deshalb kommt es zuerst.

## 4. Phase 1: Datenpfad-Spike

Ziel: Das riskanteste Stück zuerst klären, bevor eine öffentliche API festgelegt wird. Der Code entsteht schon in der Zielstruktur unter `src/core/`, darf aber hart verdrahtet sein: ein Topic, zwei bis drei Domains, keine Konfiguration und keine Plugins. Was das Gate besteht, wird weiterverwendet.

| AP | Inhalt | Abnahme | Größe |
|---|---|---|---|
| 1.1 Reader-Cache | `ddsi_rhc_ops` (store, unregister_wr, relinquish_ownership, free, get_state) und die nötigen `dds_rhc_ops`. FIFO mit Statusbits, Writer-GUID, Zeitstempel. Begrenzter Puffer mit Strategie bei Überlauf, nimmt gegenüber Cyclone immer an. Verlust eines Writers als Ereignis in derselben Reihenfolge wie Daten. | T1 und T2 am Eingang | L |
| 1.2 Opaque-Sertype | `ddsi_sertype_ops` und `ddsi_serdata_ops`: Payload durchreichen, Key aus Keyhash (falls vorhanden), optional die Key-Funktionen eines Typ-Deskriptors | T2 mit und ohne Keyhash, mit und ohne Typ | L |
| 1.3 Minimale Bridge | Ein Participant pro Domain, Reader mit `DDS_IGNORELOCAL_PARTICIPANT`, ein gespiegelter Writer pro Quell-Writer (QoS übernehmen), Weiterleitung per `dds_forwardcdr`, Spiegel löschen, wenn das Verlust-Ereignis in der Queue an der Reihe ist. QoS des Quell-Writers aus `DCPSPublication`. `TRANSIENT_LOCAL` ohne Identität ablehnen | T1 Ende-zu-Ende, T3, T10 | M |
| 1.4 Puffer und Worker pro Kante | Eine Bridge pro Kante mit eigenem Reader-Cache und Thread, `drop-oldest`, `drop-newest` | T4 | M |
| 1.5 Messungen | Zahl der Entities und Speicher bei der Spiegelung pro Writer (z. B. 10, 100, 1000 Quell-Writer), Durchsatz und Latenz auf einer Kante | Zahlen im Spike-Bericht | S |
| 1.6 Spike-Bericht | `docs/design/spike-report.md`: Ergebnisse, Messungen, Entscheidungen, nötige Änderungen an der Architektur | Bericht liegt vor | S |

**Stand AP 1.2:** Umgesetzt in `src/core/src/sertype.c`, vor AP 1.1, weil der Reader-Cache darauf aufbaut. Ergebnisse:

- **Ein Sertype genügt** für beide Fälle, mit und ohne Typ. Identität ist immer der 16-Byte-Keyhash: empfangen, aus dem Typ berechnet oder eine Ersatznummer. Der berechnete stimmt mit dem von Cyclone überein.
- **Weitergabe an eine andere Domain:** Cyclones eigene Umwandlung verliert den Keyhash. Der Router wandelt deshalb selbst um und teilt dabei die Payload, statt sie zu kopieren.
- **Dispose nur per Keyhash:** weiterleitbar, wenn der Typ bekannt und der Key kurz ist. Sonst meldet das Sample, dass es keine Payload hat, und die Bridge zählt es.
- **PSMX** (Shared Memory) wird nicht unterstützt.

**Stand AP 1.1:** Umgesetzt in `src/core/src/reader_cache.c`. T1 und T2 am Eingang sind grün. Ergebnisse:

- **Statusbit-Modell:** Jede Operation ist ein eigenes Ereignis mit Art (Daten oder nur Key), Statusbits und Quell-Zeitstempel. Dispose und Unregister kommen mit dem serialisierten Key an. Der Verlust eines Writers ist ein Ereignis ohne Sample.
- **Pufferverhalten:** Der Cache nimmt immer an, `drop-oldest` oder `drop-newest`, Verluste werden gezählt. Es gibt keine Duplikate.
- **Abholen:** Der Worker wartet mit einem normalen Waitset auf `DATA_AVAILABLE` und holt die Ereignisse direkt aus dem Cache. `dds_take` unterstützt er nicht, weil das weder Writer-GUID noch Statusbits liefert.
- **Speicher:** Ohne Keyhash und Typ blieb er bei 60.000 wechselnden Keys praktisch konstant.
- **Partitionen** kennt der Cache nicht, die ordnet die Bridge zu (AP 1.3).
- **Grenze der Quelle:** Ein Writer mit `KEEP_LAST` darf ein Sample ersetzen, bevor es übertragen ist. Der Router sieht es dann nie.

**Stand AP 1.3:** Umgesetzt in `src/core/src/bridge.c`, eine Quelle und ein Ziel. T1, T3 und T10 sind Ende zu Ende grün, dazu T2 bis auf den Dispose nur per Hash. Ergebnisse:

- **Spiegelung pro Writer trägt** funktional: Ownership, Partition, Liveliness, Unregister und Autodispose der Quelle wirken am Ziel ohne eigene Logik im Router. Was sie an Entities und Speicher kostet, misst AP 1.5.
- **Kein Warten auf die Discovery nötig**, weil die QoS eines Writers immer vor seinen Daten verfügbar ist (Architektur 6.2).
- **Kein eigener Schutz vor Schleifen nötig:** `DDS_IGNORELOCAL_PARTICIPANT` genügt, geprüft mit drei Domains und Bridges zwischen allen Paaren.
- **Ohne Keyhash und Typ:** Volatile Writer werden mit `KEEP_ALL` gespiegelt, `TRANSIENT_LOCAL` wird abgelehnt und gezählt.
- **Anhalten:** Die Bridge lässt sich stoppen und wieder starten. Sie empfängt weiter und holt danach auf, solange der Puffer reicht.

**Stand AP 1.4:** Die geplante Queue pro Kante entfällt. Mehrere Bridges auf derselben Quelle leisten dasselbe ohne zusätzlichen Code. T4 ist grün. Ergebnisse:

- **Fan-out ohne Verteiler:** Cyclone übergibt allen Readern dasselbe Sample, geprüft über den Zeiger. Kosten sind ein Reader und dessen Bestätigungen pro Kante, das misst AP 1.5.
- **Blockiertes Ziel:** Die andere Kante bekommt alle Samples in Reihenfolge. Die blockierte hält ihre Puffergrenze exakt ein, und jedes Sample ist als geschrieben, verworfen oder wartend gezählt.
- **`block` gestrichen:** Es müsste Cyclones Empfangs-Thread anhalten.
- **n:m:** Fan-out und Fan-in geprüft mit 3 → 4,5 und 4,5 → 9. Weitergeleitete Daten laufen nicht über eine Zwischendomain weiter (Architektur 6.2).

**Stand AP 1.5 und 1.6:** Messungen und Entscheidungen stehen im [Bericht](spike-report.md). Aus den Messungen folgte ein Worker pro Kante. Er ist umgesetzt (`src/core/src/edge.c`) und nimmt aus AP 2.2 und 2.3 vorweg: Reader auf `DCPSPublication`, Bridges pro Writer-Gruppe, Zuordnung der Quelle.

### Gate G1

Weiter zu Phase 2 nur, wenn:

- T1 bis T4 grün sind, ebenso T10.
- Entschieden ist:
  - das Statusbit-Modell
  - das Pufferverhalten
  - ob die Spiegelung pro Writer trägt (sonst Rückfall auf einen Writer pro Quelldomain, Architektur 14)
  - ob ein Sertype mit optionalen Key-Funktionen funktioniert
  - wie der Keyhash beim Empfang und Senden fließt
- Die Upstream-Themen mit dem Cyclone-Projekt angesprochen sind (Abschnitt 8).

Fällt G1 negativ aus, wird zuerst die Architektur angepasst, bevor Phase 2 beginnt.

## 5. Phase 2: MVP (Release 11.1.0)

| AP | Inhalt | Abhängig von | Abnahme | Größe |
|---|---|---|---|---|
| 2.1 Konfiguration | XML-Parser aus `ddsrt` (`ddsrt_xmlp_*`, exportiert). Konfigurationsmodell, unbekannte Elemente als Komponenten, `${…}`-Expansion, Validierung (Flags, Bidirektional ohne `MODIFIES`, Security-Policy), XSD des Kerns | G1 | Unit-Tests für Parser und Validierung, T9 (Ladeteil) | M |
| 2.2 Domains und Discovery | Domains aus der Konfiguration, Reader auf den Built-in Topics, Endpoint-Registry, Zuordnung zu Routen per Glob, Kanten aus `from`/`to`/`Mesh` | 2.1 | Unit-Tests, Integrationstest Fan-out/Fan-in/Mesh mit reinem Include/Exclude | M |
| 2.3 Bridges | Reader-Gruppierung, Spiegel-Writer aus dem Spike, Quellzuordnung bei überlappenden Partitionen, Fan-in-Regel `instances="shared"` | 2.2 | T6, T3 mit drei Domains | M |
| 2.4 Type Resolver | TypeInfo der Quelle aus der Discovery, `dds_find_topic` bzw. `dds_create_topic_descriptor` asynchron mit Timeout, Key-Funktionen an den Sertype, Kanten mit `NEEDS_TYPE` erst nach erfolgter Auflösung anlegen, Zustand „wartet auf Typ“ | 2.3 | T7 (mit einem Test-Filter-Plugin) | M |
| 2.5 Plugin-ABI v1 und Pipeline-Host | `plugin.h` mit Registry, Loader nach dem PSMX-Muster (`<Plugin type library>`, Standardname `router_<type>`, Einstieg `<type>_create_router_plugin`, `ddsrt_dlopen`/`ddsrt_dlsym`, ABI-Prüfung, Größe der Ops-Strukturen), Transform-Ops, Accessoren für Endpoint und Sample, Copy-on-Write, `ref`/`unref`, `dds_router_expand`, Statistik-Zähler. Anschließend wird die **ABI v1 eingefroren** | 2.3, G1 | T8, Header als C++ | L |
| 2.6 `std-transforms` | `TopicRename`, `Partition` (Map, Prefix, Postfix), `Qos` als eigene Plugin-Bibliothek, inklusive XSD-Fragment | 2.5 | Integrationstests je Komponente, Partition-Beispiel aus den Anforderungen | M |
| 2.7 CLI | `cyclonedds-router -c <quelle>` (mehrfach möglich, Datei oder Inline-XML wie bei `CYCLONEDDS_URI`, aber ohne Umgebungsvariable), `--check` (nur validieren), Log-Level, sauberes Beenden bei SIGINT/SIGTERM, Exit-Codes | 2.1 | Smoke-Test in der CI | S |
| 2.8 Beispiele und Doku | `examples/config/` (die Szenarien aus den Anforderungen), `examples/plugin_c/`, Sphinx-Gerüst, Benutzerhandbuch für Konfiguration und Plugin-API | 2.6, 2.7 | Beispiele laufen in der CI | M |
| 2.9 Release 11.1.0 | Umgesetzt, siehe unten. Offen: Release veröffentlichen | alle | Pakete bauen auf allen drei Plattformen | S |

**Stand AP 2.9:** Umgesetzt in `scripts/package.sh`, `scripts/test-package.sh` und `.github/workflows/package.yml`. Ergebnisse:

- Ein Archiv je Plattform (Linux x86_64 und aarch64, macOS arm64, Windows x86_64) mit Router, Plugins, Cyclone, `idlc`, Headern und Beispielen. Es läuft nach dem Entpacken an jedem Ort, auch zum Bauen eigener Plugins.
- Cyclone ist mit DDS Security gebaut und braucht dafür OpenSSL 3. Auf macOS und Windows liegt es bei, unter Linux wird das des Systems benutzt. **Folge:** Bei Sicherheitslücken in OpenSSL braucht es für macOS und Windows ein neues Paket.
- Gebaut wird unter Linux auf Ubuntu 22.04, damit die Pakete auch auf anderen Distributionen laufen (ab glibc 2.35).
- **Version:** Der Router hat immer die Version des Cyclone DDS, für das er ist. Branches werden mit dem `master` von Cyclone gebaut, ein Tag mit dem gleichnamigen Tag von Cyclone. Ändert Cyclone auf `master` die Minor- oder Major-Version, bricht CMake ab, bis der Router nachzieht.
- Ein Tag wie `11.1.0` erzeugt den Entwurf eines Releases mit Prüfsummen. Veröffentlichen muss ihn ein Mensch.
- Die macOS-Programme sind nicht mit einer Apple-Entwickler-ID signiert, macOS warnt deshalb nach dem Herunterladen.
- Auf GitHub laufen die Tests unter Linux (auch mit Address- und Thread-Sanitizer), Windows und macOS, ebenso Bau und Test der Pakete. Für macOS ist oft kein Runner frei, dann bricht GitHub die Jobs nach 15 Minuten ab. Unter Windows gibt es keine HTTP-Tests, und Compiler-Warnungen sind dort noch keine Fehler.

**Stand AP 2.4:** Umgesetzt in `src/core/src/type.c` und `edge.c`, dazu aus AP 3.1 die Types-Plugins und der typisierte Zugriff. Ergebnisse:

- Transient-Local-Writer mit Key, die keinen Keyhash schicken, werden jetzt weitergeleitet, wenn der Typ von der Quelle oder aus einem Plugin kommt.
- Aufgelöst wird nur bei Bedarf (Architektur 5.1). Alle anderen Topics laufen ohne Wartezeit wie bisher.
- Ein per TypeLookup geholter Typ ergibt denselben Keyhash wie der von `idlc` erzeugte (Test `router_type lookup`).
- T7 ist grün bis auf das künstlich verzögerte TypeLookup, dafür fehlt im Test ein Eingriff in Cyclone.
- Cyclone muss mit `ENABLE_TYPELIB` und `ENABLE_TYPE_DISCOVERY` gebaut sein (Standard).
- Getestet nur mit Cyclone als Gegenstelle, nicht mit anderen Herstellern.

**Stand AP 2.5 und 2.6:** Umgesetzt in `src/core/src/{params,registry,pipeline}.c`, `src/plugins/std_transforms` und `examples/plugin_c`. Topic-Namen, Partitionen und QoS lassen sich per Konfiguration ändern, eigene Plugins können Writer und Samples verwerfen und serialisierte Daten ändern. Ergebnisse:

- Der Spiegel bekommt ein eigenes Topic, denn eine Komponente kann den Namen pro Quell-Writer unterschiedlich setzen.
- Cyclone exportiert `ddsrt_dlopen`/`ddsrt_dlsym` nicht. Der Router hat dafür rund 50 Zeilen eigenen Code, die Windows-Variante läuft in der CI.
- `--check` lädt auch die Plugins und prüft deren Parameter.
- Statt Regex gibt es Muster mit `*` und `?` (Architektur 7.2).
- Noch offen: Einfrieren der ABI, Prüfung der XSD für Elemente fremder Plugins.

**Stand AP 2.1, 2.2 und 2.7:** Umgesetzt in `src/core/src/config.c`, `router.c` und `src/tool/main.c`. Das Programm verbindet Domains per Konfigurationsdatei (Fan-out, Fan-in, Mesh, Include/Exclude auf Topic-Namen). Noch offen:

- 2.1: Prüfung der Security-Policy, `queue` und `overflow` sind noch nicht pro Topic einstellbar
- 2.2: Filter auf Typ- und Partitionsnamen
- 2.3: Fan-in-Regel `instances="shared"`. Bis dahin teilen sich mehrere Quellen im selben Ziel-Topic die Instanzen ohne Warnung
- 2.7: Windows-Teil (Signalbehandlung) wird gebaut, das Beenden mit Strg+C ist aber nicht getestet

Parallelisierbar nach 2.3: 2.4 und 2.5. Nach 2.5: 2.6 und 2.7.

## 6. Phase 3: Typen vom Nutzer, Processors, Admin

| AP | Inhalt | Abnahme | Größe |
|---|---|---|---|
| 3.1 Typen vom Nutzer | Erledigt, siehe unten | T5, Beispiel `examples/config/types.xml` | M |
| 3.2 Processor-Host | Erledigt, siehe unten | Unit- und Integrationstests | M |
| 3.3 `std-processors` | `Latest` ist erledigt. `Merge` und `Split` entfallen, das geht mit Routen (Architektur 6.4). Offen ist `RateLimit` in `std-transforms` | Integrationstests | S |
| 3.4 Statische Routen | `<Topic>` legt Reader und Writer ohne Discovery an, der Typ kommt aus `<TypeMap>` | Integrationstest `TRANSIENT_LOCAL` | S |
| 3.5 Hot-Reload | Entfällt, wird nicht gebraucht. Eine geänderte Konfiguration gilt nach einem Neustart | – | – |
| 3.6 `admin`-Plugin, Statistik | Statistik-Topics aus den Zählern des Kerns, eigene IDL des Plugins | Integrationstest | S |
| 3.7 Adapter (Datensenken und -quellen) | Erledigt, siehe unten | Integrationstest mit lokalem HTTP-Server. Ist dieser langsam oder weg, laufen Inputs und andere Routen ungestört weiter | M |

**Stand AP 3.1:** Umgesetzt in `src/core/src/idl.c` und `registry.c`. Ergebnisse:

- Dynamic Types werden nicht gebraucht. `libidl` erzeugt aus der Datei dieselben Metadaten wie `idlc`, im Test Byte für Byte gleich (Vererbung, Unions, Enums, Bitmasks, optionale Felder, rekursive Typen, `#pragma keylist`).
- Der Präprozessor von `idlc` ist nicht in der Bibliothek. Unterstützt werden `#include`, Include-Guards und `#pragma once`, für alles andere die Ausgabe von `idlc -E`.
- `libidl` schreibt seine Fehlermeldungen direkt nach stderr, nicht ins Log von Cyclone.
- Ob Cyclone aus den Metadaten einen Deskriptor erzeugen kann, zeigt sich erst beim Start und nicht mit `--check`, weil es dafür einen Participant braucht.

**Stand AP 3.2 und 3.3:** Umgesetzt in `src/core/src/processor.c` und `src/plugins/std_processors`. Ergebnisse:

- Ein Input ist eine vorhandene Kante mit dem Processor als Senke. Der Spiegel-Writer ist aus der Bridge nach `writer.c` ausgelagert und wird von den Outputs mitbenutzt.
- Durchsatz und Latenz normaler Routen sind unverändert.
- Nicht Teil davon: `Aggregate`, `Join` und `Split` nach Feldern ohne eigenes Plugin. Sie warten auf den generischen Feldzugriff (Architektur 10).
- Ein Best-Effort-Writer an einem Output entsteht erst mit dem ersten weitergeleiteten Sample. Leser, die ihn noch nicht kennen, können dieses verpassen.
- Statistikzähler der Processors sind noch nicht abrufbar (kommt mit dem Admin-Plugin).

**Stand AP 3.7:** Umgesetzt in `src/core/src/processor.c` und `examples/http_c`. Ergebnisse:

- Der Kern hat nur zwei Callbacks (`start`, `on_wake`) und eine Funktion (`dds_router_processor_wake`) dazubekommen. Die geplante Warteschlange ist im Beispiel statt im Kern, Begründung in Architektur 6.4.
- Getestet mit einem Server, der nicht antwortet, und einem, der keine Verbindungen annimmt: Eine Route mit demselben Topic liefert währenddessen alle Samples. Danach kommen das erste und die neuesten an, so viele, wie in die Warteschlange passen.
- Ein Sample kann doppelt ankommen, wenn die Verbindung vor der Antwort abbricht. Dispose und Unregister sendet das Beispiel nicht.
- Beim Beenden bricht das Beispiel eine laufende Anfrage ab, das dauert bis zu etwa einer Sekunde. Noch nicht gesendete Samples gehen dabei verloren.
- Das Beispiel braucht libcurl. Fehlt es, werden das Beispiel und seine Tests nicht gebaut. Die Tests gibt es nur für Unix.
- Der Router ignoriert `SIGPIPE`, sonst könnte eine Bibliothek in einem Plugin ihn beenden, wenn die Gegenseite die Verbindung schließt.

## 7. Phase 4: Feldzugriff-Plugins, Remote-Admin

| AP | Inhalt | Voraussetzung | Größe |
|---|---|---|---|
| 4.1 `std-field` | `Field`, `Aggregate`, `Join` | Feldzugriff in Cyclone (Upstream-Track) | L |
| 4.2 `std-filter` | Ausdruckssprache des Plugins (Untermenge von DDS-SQL), Metadaten sofort, Felder mit Feldzugriff | Metadaten-Teil jederzeit, Felder wie 4.1 | M |
| 4.3 Remote-Administration | Request/Reply im `admin`-Plugin: Routen an/aus, Status | 3.6 | M |
| 4.4 `<IgnoreRouters/>` | Markierung in `USER_DATA`, Filter in der Discovery | – | S |

Später: `on-demand`, weitere Backends (Record/Replay).

## 8. Upstream-Track mit Cyclone (parallel)

Läuft ab Phase 1 neben der Implementierung her. Jeder Beitrag hat im Router eine Übergangslösung, damit nichts blockiert ist. Einzige Ausnahme ist Phase 4.1.

| Beitrag | Start | Übergang im Router |
|---|---|---|
| Reader, der jede Operation liefert, bzw. stabile RHC-Schnittstelle | nach dem Spike, mit dem Spike-Code als Beleg | eigener RHC aus AP 1.1 |
| Keyhash an einen eigenen Sertype durchreichen | sobald der Spike den Bedarf bestätigt | Einschränkungen nach Architektur 5.3 |
| Topic-Deskriptor aus IDL zur Laufzeit als Bibliotheksfunktion, mit Präprozessor | jetzt, der Bedarf ist mit AP 3.1 belegt | `idl.c` |
| Generischer Feldzugriff in C | früh anstoßen, weil Phase 4.1 darauf wartet | keiner, Plugins arbeiten solange typisiert |

## 9. Querschnittsthemen

- **Eclipse-Prozess:** Jeder Commit mit `Signed-off-by` (`git commit -s`), ECA muss unterschrieben sein. Kleine PRs pro Arbeitspaket, Designentscheidungen stehen in der PR-Beschreibung, damit das Review sie gezielt korrigieren kann.
- **Code-Stil und Struktur** wie in `cyclonedds`: `dds_return_t` und `DDS_RETCODE_*`, `ddsrt_` für alles Plattformabhängige, Plugin-Laden und Konfiguration nach Cyclones eigenem Muster, `dds_router_`-Präfix für die öffentliche API, `dds__router_`-Präfix intern, Export-Makros über `GenerateExportHeader`.
- **Tests:** CUnit über ctest, Integrationstests mit dem Harness aus AP 0.3, Sanitizer-Läufe in der CI, Coverage-Bericht ab Phase 2.
- **ABI-Stabilität:** Ab dem Einfrieren in AP 2.5 prüft ein CI-Job die ABI gegen den letzten Release (z. B. mit `abi-compliance-checker`).
- **Logging** über Cyclones Log-Kategorien, keine eigene Logging-Infrastruktur.
- **Sicherheit:** Plugins laufen im Prozess, das wird dokumentiert. Plugin-Pfade sind nur aus der Konfiguration ladbar.

## 10. Risiken

| Risiko | Auswirkung | Gegenmaßnahme |
|---|---|---|
| RHC-Schnittstelle ist halb-intern und ändert sich zwischen Cyclone-Versionen | Router bricht bei Cyclone-Updates | Cyclone-Version fest pinnen, Upstream-Beitrag, dünne Kapselung in `reader_cache.c` |
| Opaque-Sertype braucht `ddsi`-Header, die nur teilweise öffentlich sind | Build gegen installiertes Cyclone schwierig | Im Spike gegen ein installiertes 11.1.0 bauen, nicht gegen den Build-Baum |
| Spiegelung pro Writer erzeugt zu viele Entities | Speicher und Discovery-Last in großen Systemen | Messung in AP 1.5, Rückfall nach Architektur 14 |
| Keyhash kommt nicht bis zum Sertype | Instanzen ohne Typ nicht unterscheidbar | Einschränkung dokumentieren, Upstream-Beitrag |
| `ddsrt_dlopen` und `ddsrt_expand_vars` sind im Header, aber nicht exportiert | Plugin-Loader und `${…}`-Expansion können sie nicht nutzen | Export upstream vorschlagen, bis dahin kleine Eigenimplementierung im Router |
| Feldzugriff in Cyclone kommt spät oder gar nicht | Phase 4.1 verzögert sich | Plugins können solange typisiert arbeiten. Notfalls Feldzugriff als eigene Bibliothek außerhalb des Kerns |
| ABI wird zu früh eingefroren | spätere Brüche | Einfrieren erst nach G1 und AP 2.5, Erweiterung nur über die Größe der Ops-Strukturen |

## 11. Erste konkrete Schritte

1. AP 0.1: Gerüst anlegen, Cyclone 11.1.0 lokal bauen und installieren.
2. AP 0.2: CI mit gecachtem Cyclone.
3. AP 0.3: Test-Harness mit den Testtypen für T1 bis T4.
4. AP 1.1 und 1.2 parallel beginnen. Beide sind Voraussetzung für 1.3.
