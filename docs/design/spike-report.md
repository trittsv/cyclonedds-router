# Bericht zu Phase 1: Datenpfad-Spike

Stand: 22.12.2026, Cyclone DDS 11.1.0. Bezug: [Architektur](architecture.md) · [Implementierungsplan](implementation-plan.md)

## 1. Ergebnis

Der Datenpfad trägt. Der Router leitet Daten ohne Typinformation unverändert weiter, einschließlich Dispose, Unregister, Quell-Zeitstempel und QoS der Quell-Writer. T1, T3, T4 und T10 sind grün. T2 ist es bis auf einen Fall, der sich mit Cyclone als Quelle nicht über das Netzwerk erzeugen lässt: ein Dispose, der nur aus einem Keyhash besteht. Er ist auf Ebene des Sertypes getestet.

Die Messungen haben eine Änderung erzwungen: ein Worker pro Kante statt pro Topic und Kante. Sie ist umgesetzt (Abschnitt 4).

## 2. Entscheidungen für Gate G1

| Frage | Ergebnis |
|---|---|
| Statusbit-Modell | Jede Operation ist ein eigenes Ereignis mit Art, Statusbits und Quell-Zeitstempel. Der Verlust eines Writers ist ein Ereignis ohne Sample in derselben Reihenfolge |
| Pufferverhalten | Ein begrenzter Puffer pro Bridge, der gegenüber Cyclone immer annimmt. `drop-oldest` oder `drop-newest`, Verluste werden gezählt. `block` entfällt |
| Spiegelung pro Quell-Writer | Trägt. Rund 7 bis 10 kB pro Spiegel. Kein Rückfall auf einen Writer pro Quelldomain nötig |
| Ein Sertype mit optionalen Key-Funktionen | Funktioniert, mit und ohne Topic-Deskriptor |
| Weg des Keyhash | Beim Empfang direkt aus `ddsi_rdata`. Beim Senden aus dem Sample, das der Router selbst in die Zieldomain umwandelt |
| Upstream-Themen angesprochen | **Offen.** Vorschläge stehen in Architektur 10 |

## 3. Messungen

Apple M1 Max, macOS, Loopback, optimierter Build. Quelle, Router und Ziel sind getrennte Prozesse, alle auf demselben Rechner. Zuverlässige Übertragung, volatil. Jeder Wert stammt aus einem einzelnen Lauf und dient zur Einordnung, nicht als Benchmark. Nachmessen mit `router_benchmark` (siehe `tests/benchmark.c`).

**Durchsatz bei maximaler Senderate**

| Größe | Ziele | Empfangen pro Ziel | Vom Router verworfen |
|---|---|---|---|
| 100 Byte | direkt, ohne Router | 134.000/s | |
| 100 Byte | 1 | 92.000/s | 0 |
| 100 Byte | 2 | 78.000/s | 6 % |
| 100 Byte | 4 | 55.000/s | 9 bis 13 % |
| 8000 Byte | direkt, ohne Router | 104.000/s (829 MB/s) | |
| 8000 Byte | 1 | 71.000/s (565 MB/s) | 0 |
| 8000 Byte | 2 | 59.000/s (475 MB/s) | 0 bis 1 % |

Bei mehreren Zielen konkurrieren auf einem Rechner auch die Empfänger um die CPU. Die Verluste zeigen aber, was in Architektur 6.3 steht: Der Router bremst eine zuverlässige Quelle nicht, wenn er nicht nachkommt.

**Latenz** (100 Byte, etwa 700 Samples/s)

| Weg | Median | 99 % |
|---|---|---|
| direkt | 0,12 ms | 1,5 ms |
| über den Router | 0,24 ms | 1,6 ms |
| über den Router, 2 Ziele | 0,26 ms | 2,9 ms |

**Speicher im Router**, vor der Änderung aus Abschnitt 4

| Quell-Writer | Topics | Vor dem Start, pro Writer | Spiegel, pro Writer |
|---|---|---|---|
| 10 | 1 | 9 kB | 7,6 kB |
| 100 | 1 | 4 kB | 7,1 kB |
| 1000 | 1 | 4 kB | 6,6 kB |
| 100 | 100 | 44 kB | 10,2 kB |
| 300 | 300 | 100 kB | 10,0 kB |

1000 Spiegel legt der Router in 25 ms an. Das ist nur das lokale Anlegen. Wie lange andere Teilnehmer für ihre Discovery brauchen, ist nicht gemessen.

## 4. Änderung: ein Worker pro Kante

Die letzten beiden Zeilen zeigen ein Problem mit vielen Topics. Jede Bridge hatte einen eigenen Reader für `DCPSPublication` und hielt damit die QoS **aller** Writer der Domain. Der Speicher wuchs quadratisch, und jede Bridge hatte einen Thread.

Thread, Waitset und der Reader für `DCPSPublication` gehören deshalb jetzt zur Kante (`src/core/src/edge.c`). Der Worker sieht alle Writer der Quelldomain und legt die Bridges selbst an und entfernt sie wieder. Eine eigene Discovery-Komponente entfällt.

| Quell-Writer | Topics | Vorher, gesamt pro Writer | Jetzt, gesamt pro Writer |
|---|---|---|---|
| 100 | 1 | 10,6 kB | 11,5 kB |
| 100 | 100 | 54 kB | 19,6 kB |
| 300 | 300 | 110 kB | 18,8 kB |
| 1000 | 1000 | nicht gemessen | 18,6 kB |

Durchsatz und Median der Latenz mit einem Ziel sind unverändert (91.000/s, 0,24 ms). Mit vier Zielen verwarf der Router in einem einzelnen Lauf 13 bis 18 % statt 9 bis 13 %, der Durchsatz pro Ziel blieb etwa gleich. Ob das an der Änderung liegt oder Streuung ist, ist nicht untersucht.

Der Preis: Blockiert ein Schreibaufruf, hält er alle Topics dieser Kante auf. Andere Kanten sind nicht betroffen.

**Falle in Cyclone:** Jeder Lesezugriff setzt `DATA_AVAILABLE` zurück, auch ein `dds_peek_instance` auf einen anderen Writer. Wer darauf wartet und zwischendurch nachschlägt, verpasst neue Einträge. Die Kante wartet deshalb mit einer ReadCondition auf ungelesene Publikationen.

## 5. Einschränkungen und offene Punkte

- Linux, Windows und die CI sind nicht getestet, ebenso keine anderen DDS-Implementierungen.
- Alles Weitere steht in Architektur 14.
