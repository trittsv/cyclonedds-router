# Zweites Architektur-Review des Cyclone DDS Routers

17.12.2026 · [Überarbeiteter Entwurf](architecture.md) · [Erstes Review](architecture-review.md)  
Geprüfter Stand von `architecture.md` · SHA-256 `64e2346049d153fce544444bc6df378cbe4e2c826edab1db47f48a4ae7a3d3cb`

**Empfehlung für Schritt 0** — Den Datenpfad-Prototyp starten und T2 sowie T4 vor der Abnahme erweitern. Der eigene Reader History Cache (RHC) löst das Problem der zusammengefassten Zustandsmeldungen konzeptionell. Zwei entscheidende Fragen liegen außerhalb dieses Caches. Wie behandelt Cyclone unbekannte Keys vor und nach dem FIFO? Welcher Thread kann noch schreiben, wenn ein anderer Ausgang blockiert?

Grundlage sind der Entwurf und die unten verlinkten Quellstellen von Cyclone DDS 11.1.0. Es liegt noch kein ausführbarer Router vor. Die Tests sind Vorschläge, keine gemessenen Ergebnisse.

## Abgleich mit dem ersten Review

| Bisheriger Befund | Bewertung des neuen Entwurfs |
|---|---|
| 1 · Lifecycle | Eigener RHC, kombinierbare Statusbits und T1 adressieren die ursprüngliche Lücke. Überlauf und Writer-Verlust bleiben offen. |
| 2 · Fehlende Keyhashes | Einschränkungen sind dokumentiert. Die Instanzverwaltung außerhalb des RHC fehlt noch in T2. |
| 3 · Rückkopplungen | Für einen Router mit einem Participant pro Domain sind Ignore-Local, GUID-Prüfung und T3 schlüssig. |
| 4 · Typvertrauen | Kandidaten, explizite Zuordnung und T5 klären die Namensgleichheit. |
| 5 · Quellzuordnung | Empfangspfad pro Publikation ist vorgesehen. Partitionszuordnung und Trennung der Instanzen brauchen Korrekturen. |
| 6 · Fehlende Typen | Die Voreinstellung für verpflichtende Schritte und T7 schließen ungeprüfte Weitergabe aus. Für reine Key-Ereignisse fehlt eine Regel. |
| 7 · Plugin-ABI | Metadaten, Referenzen, Copy-on-Write und Unregister sind ergänzt. T8 setzt teilweise spätere Laufzeitfunktionen voraus. |
| 8 · Umkehrbarkeit | Validierung und T9 klären die eingebauten Regeln. Für Plugin-Inversen fehlt der Aufrufvertrag. |

## P0 · In Schritt 0 nachweisen

### 1. Der eigene FIFO umgeht Cyclones Instanzverwaltung nicht

[Opaque-Modus](architecture.md#L126) · [T2](architecture.md#L514)

Beim Empfang ruft Cyclone bereits vor der Übergabe an den RHC die Instanzsuche auf. Beim Schreiben findet erneut eine Suche statt. Die Schlüsselverwaltung vergleicht Schlüssel über `eqkey` und speichert eine untypisierte Darstellung über `to_untyped`. Auch wenn der Router selbst keine Instanzen speichert, muss sein Opaque-Sertype diese Operationen sinnvoll implementieren. Ohne Keyhash kann er aus A1 und A2 im Allgemeinen nicht erkennen, dass beide dieselbe Instanz betreffen. T2 prüft bisher vor allem die Verdrängung am Eingang.

**Entscheidung und Test.** Für den Fall ohne Identität die internen Ersatzschlüssel, ihren Gültigkeitsbereich und ihre Freigabe spezifizieren. Keine interne Ersatz-ID als echten Keyhash ausgeben. T2 mit getrennten Prozessen und einem typisierten Ziel-Reader ausführen. Für A1, B1, A2, Dispose(B) am Ausgang alle vier Operationen prüfen. Am Ziel muss A mit A2 aktiv und B disposed sein. Den Lauf mit vielen wechselnden Keys wiederholen, nach dem Leeren die Speicherbelegung prüfen und für nicht unterstützte History-Konfigurationen eine eindeutige Ablehnung erwarten.

Quellstellen · [Empfang](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/src/ddsi_receive.c#L2109) · [Schlüsselvergleich](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/src/ddsi_tkmap.c#L79) · [Schlüsselspeicher](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/src/ddsi_tkmap.c#L188) · [Ausgang](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsc/src/dds_write.c#L322)

### 2. Getrennte Warteschlangen garantieren keinen unabhängigen Fortschritt

[Backpressure](architecture.md#L178) · [Standard-Session](architecture.md#L229) · [T4](architecture.md#L516)

Wenn der einzige Daten-Thread synchron in einem langsamen `dds_forwardcdr` wartet, kann er auch eine volle schnelle Ausgangsqueue nicht bedienen. Der Entwurf verschiebt Thread-Pools in Phase 3. T4 verlangt die Isolation bereits in Schritt 0. Auch ein voller Eingangs-RHC braucht eine eigene Regel. Cyclone kann bei `store == false` im schnellen Zustellpfad erneut zustellen, während der langsame Pfad den Rückgabewert ignoriert. Ein bloßes `false` garantiert daher kein einheitliches Blockieren.

**Entscheidung und Test.** Bereits im Prototyp unabhängige Schreib-Worker für potenziell blockierende Ausgänge vorsehen. Pro Quell-Writer und Kante die Reihenfolge erhalten. Überlauf am Eingang getrennt vom Überlauf am Ausgang festlegen und zählen. T4 mit der Standardkonfiguration ausführen. Einen Schreibaufruf auf B gezielt festhalten, danach zehn nummerierte Samples einspeisen. C muss alle zehn in Reihenfolge vor Freigabe von B erhalten. Den RHC in einem zweiten Lauf gezielt füllen und erneut zugestellte Operationen auf Duplikate prüfen.

Quellstellen · [Langsamer Zustellpfad](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/src/ddsi_deliver_locally.c#L204) · [Schneller Zustellpfad](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/src/ddsi_deliver_locally.c#L234)

## P1 · Vor der MVP-Freigabe klären

### 3. Partitionen trennen Instanzen für einen gemeinsamen Reader nicht

[Fan-in](architecture.md#L160) · [XML-Beispiel](architecture.md#L277) · [T6](architecture.md#L518)

Zwei Writer publizieren denselben Key auf demselben Topic in den Partitionen d4 und d5. Ein Ziel-Reader abonniert beide Partitionen. Für ihn gehören die Samples weiterhin zu derselben Instanz. Ein Dispose aus d4 kann damit die von d5 beschriebene Instanz betreffen. Die Validierung des Partitionspräfixes kann das nicht ausschließen. Im Beispiel benennt die Regex nur Topics unter `rt/` um. Auch das Mesh führt mehrere Quellen je Zieldomain zusammen, ohne eine Instanzregel anzugeben.

**Änderung und Test.** Für garantierte Trennung unterschiedliche Zieltopics oder eindeutig umgeschriebene Keys verlangen. Reine Partitionsaufteilung als eingeschränkte Zustellregel dokumentieren. T6 um einen Reader für beide Partitionen erweitern. Das gesamte XML-Beispiel einschließlich der expandierten Mesh-Kanten validieren und die gewünschte Instanzregel explizit setzen.

### 4. Dem Cache fehlen beim Empfang die Partitionsdaten

[RHC](architecture.md#L66) · [Quellzuordnung](architecture.md#L169) · [Sample-API](architecture.md#L393)

Cyclones `ddsi_writer_info` enthält die Writer-GUID, aber kein Partition-Set. Ein bereits vorhandener Reader kann einen neuen passenden Writer empfangen, bevor der Discovery-Thread dessen Zuordnung verarbeitet hat. Verschwindet der Writer vor dem Leeren der Queue, kann auch eine spätere Abfrage scheitern. Ein fehlender Eintrag darf nicht als Default-Partition interpretiert werden.

**Änderung und Test.** Eine versionierte Zuordnung von Domain und GUID zu Partitionen, QoS und zulässigen Kanten vorsehen. Für unbekannte Writer begrenzt puffern oder gezählt verwerfen. Bereits zugeordnete Samples behalten ihre Metadaten bis zur Freigabe. T6 mit verzögerter Discovery-Verarbeitung und sofortigem Löschen des Writers wiederholen. Keine Kopie darf auf einer unzulässigen Kante erscheinen.

Quellstelle · [Writer-Information und RHC-Callbacks](https://github.com/eclipse-cyclonedds/cyclonedds/blob/11.1.0/src/core/ddsi/include/dds/ddsi/ddsi_rhc.h#L34)

### 5. Writer-Verlust kann gepufferte Daten überholen

[Operationsreihenfolge](architecture.md#L39) · [Writer-Lebenszyklus](architecture.md#L179) · [offene Writer-Zuordnung](architecture.md#L535) · [T10](architecture.md#L522)

Ein Write für A wartet noch in der Ausgangsqueue. Die Discovery meldet den Writer als verschwunden. Wird Unregister sofort ausgeführt, kann das spätere Write A erneut registrieren. Teilen sich zwei Quell-Writer einen Ziel-Writer, kann das Abmelden des ersten außerdem die noch aktive Registrierung des zweiten entfernen. Die Wahl der Writer-Granularität beeinflusst damit direkt T10.

**Änderung und Test.** Writer-Verlust und Wiederkehr in dieselbe Reihenfolge wie Daten einordnen. Registrierungen pro Ausgang anhand erfolgreich weitergeleiteter Operationen führen. Bei gemeinsamem Writer erst nach der letzten Registrierung abmelden. Für den Prototyp einen Ziel-Writer pro Quell-Writer als Referenz verwenden. T10 mit angehaltenem Ausgang, zwei Writern derselben Domain und demselben Key ausführen. Nach dem ersten Verlust muss die zweite Registrierung bestehen bleiben. Nach dem letzten Verlust darf kein altes Write die Instanz reaktivieren.

### 6. Ein bekannter Typ garantiert keine Felder bei Dispose und Unregister

[Fehlender Typ](architecture.md#L142) · [Feldfilter](architecture.md#L149) · [Statusbits](architecture.md#L390)

Ein Write für Key K erfüllt `pose.x > 0` und wird weitergeleitet. Danach kommt ein Dispose mit ausschließlich dem Key. Das Feld x ist kein Key-Feld und fehlt. Weder erneuter TypeLookup noch die Regel für fehlende Typen lösen diesen Fall. Wird der Dispose verworfen, kann K am Ziel aktiv bleiben. Dasselbe Problem entsteht bei einem Split nach Feldwert oder beim Verdrängen des letzten Dispose durch `drop-oldest`.

**Änderung und Test.** Je Kante festlegen, wie Lifecycle-Operationen für bereits ausgegebene Instanzen behandelt werden. Für Feld-Splits die tatsächlich belieferten Ausgänge speichern. Bei Verlust einer Lifecycle-Operation den betroffenen Zustand explizit als unvollständig melden oder eine Wiederherstellung vorsehen. T7 um einen zugelassenen und einen nie zugelassenen Key mit anschließendem Key-only-Dispose erweitern. Nur der zuvor belieferte Ausgang soll die Abmeldung für den zugelassenen Key erhalten.

## P2 · Vor dem Festschreiben der ABI v1

### 7. Der Vertrag für inverse Plugins und die Ausführung von T8 fehlen

[Umkehrbarkeit](architecture.md#L166) · [Transform-Ops](architecture.md#L342) · [Roadmap](architecture.md#L488) · [T8](architecture.md#L520)

Das Flag `INVERTIBLE` benennt noch keinen Aufruf für die Inverse. Die gezeigten Ops enthalten weder einen inversen Callback noch eine Richtungsangabe beim Erzeugen der Instanz. Außerdem verlangt T8 das Abschalten eines laufenden Processors und den Test veränderbarer Samples. Der MVP sieht nur Plugin-Prototypen vor, die Processor-Laufzeit folgt in Phase 2.

**Änderung und Test.** Eine inverse Komponente explizit registrieren oder die Richtung beim Erzeugen übergeben. T9 mit einem externen Präfix-Plugin in beiden Richtungen ausführen. Für T8 im MVP einen kleinen Testtreiber bereitstellen, der die echten Sample-Funktionen nutzt, Callbacks aufruft und `destroy` mit gehaltenen Referenzen unter AddressSanitizer prüft. Den vollständigen Integrationstest in Phase 2 wiederholen.
