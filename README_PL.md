# Spore v2 – granularny instrument na żywo (VST3, na macOS także AU)

Wtyczka na bieżąco nagrywa wejście do bufora (0,5–10 s) i odtwarza je jako chmurę „ziaren”, każde z własną obwiednią, wysokością i miejscem w stereo.

Z jednego kodu powstają dwie wtyczki:

| Wtyczka | Typ | Kiedy |
|---|---|---|
| **Spore** | efekt (z wejściem MIDI) | przetwarzanie śladu na żywo; otwiera projekty z v1 |
| **Spore Keys** | instrument | granie z klawiatury w hostach, które nie wysyłają nut do efektów |

## Główny panel

- **SIZE** – długość ziarna, 10–500 ms.
- **DENSITY** – ile ziaren gra jednocześnie, 2–64.
- **PITCH** – transpozycja, ±24 półtony.
- **BLUR** – losowa wysokość ziaren. Pod pokrętłem widać, co naprawdę się dzieje, np. `±9 ct + 8ve 4th`. Zakres zależy od *Blur Mode*.
- **POSITION** – skąd czytają ziarna: 0 % = najnowszy dźwięk, 100 % = najstarszy w buforze. Można też przeciągać po podglądzie fali.
- **SPRAY** – rozrzut ziaren wokół Position, w ms.
- **DECAY** – ziarno cichnie i ciemnieje w trakcie życia, przez własny ruchomy filtr.
- **FREEZE** – zatrzymuje nagrywanie; ziarna żyją dalej z zatrzymanego dźwięku. Zamrożony dźwięk zapisuje się w projekcie.
- **DRY / WET** – miks o stałej mocy. 0 % to nietknięte wejście.

Plik audio upuszczony na okno trafia do bufora (pierwsze 10 s) i zostaje zamrożony.
Dwuklik = wartość domyślna.

## Panel MORE

- **BUFFER** – *Scan* (ruch po buforze, 1 x = oryginalna prędkość), *Length*, *Low Latency*.
- **GRAIN** – *Attack*, *Release* oraz tryb wyzwalania:
  - *Auto* – odstępy wynikają z Density i Size,
  - *Free* – *Rate* w Hz,
  - *Sync* – wartości nutowe, przyklejone do siatki hosta.

  Density i Rate się nie wykluczają: przy każdym wyzwoleniu startuje tyle ziaren, ile trzeba do zadanej gęstości.
- **PITCH** – *Fine*, kwantyzacja do skali i jej podstawa. W trybie Effect za podstawę uznaje się wysokość wejścia, bo wtyczka jej nie zna.
- **TEXTURE** – *Jitter* (losowość startu), *Reverse* (jaka część ziaren gra wstecz), *Blur Mode*:
  - *Harmonic* – oktawy, kwarty i kwinty + detune do ±22 ct,
  - *Detune* – do ±50 ct,
  - *Free* – ciągły zakres do ±1200 ct; z kwantyzacją daje losowe dźwięki skali.
- **STEREO** – *Spread* (kolejne ziarna rozkładane równo), *Rnd Pan* (losowo), *Width*.
- **OUTPUT** – *Gain*, −24…+12 dB.
- **MODE** – *Effect* albo *MIDI*, z obwiednią nuty *Note A / Note R*.

## Opóźnienie

Wtyczka nie dodaje opóźnienia przetwarzania i zgłasza hostowi 0 próbek. Tor dry jest natychmiastowy.
To, co słychać jako opóźnienie tekstury, to **lookback**: ziarno musi zacząć się na tyle daleko w przeszłości, żeby nie dogonić zapisu. Podgląd fali pokazuje jego aktualną wartość.

*Low Latency* skraca lookback do minimum: przy oryginalnej wysokości ok. 0,2 ms, a przy transpozycji w górę do `(stosunek − 1) × długość ziarna`. Działa w pełni przy Position 0 % i Spray 0 ms, bo oba te pokrętła celowo cofają ziarna w przeszłość.

## MIDI

- Nuta MIDI 60 (C4, w FL Studio opisana jako C5) gra oryginalną wysokość. Do 16 głosów, pitch bend ±2 półtony, pedał sustain.
- Nuty grają to, co jest w buforze: wejście na żywo, zamrożony fragment albo wczytany plik.
- Wtyczka **nie widzi innych ścieżek DAW**. Dostaje tylko dźwięk, który host poda na jej wejście. W Spore Keys wejście jest opcjonalne (sidechain) i domyślnie wyłączone.
- FL Studio: w ustawieniach wrappera efektu Spore ustaw *MIDI input port* i ten sam port w kanale *MIDI Out*, albo użyj Spore Keys.

## Projekty z v1

Otwierają się z przeliczonymi ustawieniami, a automatyka Density, Size, Blur, Decay i Freeze znaczy to samo. Brzmienie jest bardzo zbliżone, ale nie identyczne co do próbki: silnik ma nową interpolację i dobór miejsca ziaren.
Projekt v1 z włączonym Freeze nie ma zapisanego dźwięku. Wtyczka czeka wtedy na sygnał, napełnia bufor i sama go zamraża.

## Ograniczenia

- Zamrożony dźwięk powiększa projekt (zwykle od kilkuset KB do ok. 3 MB, FLAC 24-bit).
- Limiter chroni tylko tor wet. Dry i Gain powyżej 0 dB mogą przekroczyć 0 dBFS.

## Build

Workflow `.github/workflows/build.yml` buduje obie wtyczki dla Windows i macOS. Lokalnie:

```
git clone --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git JUCE
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSPORE_BUILD_TESTS=ON
cmake --build build --config Release --parallel
```

Na Windows ścieżka repozytorium musi być krótka (limit 260 znaków). JUCE może leżeć gdzie indziej: `-DSPORE_JUCE_DIR=<ścieżka>`.

- `test_engine [grupa ...]` – testy silnika, bez JUCE; grupy można uruchamiać równolegle.
- `proc_test` – parametry, stan, migracja z v1, MIDI, brak alokacji w wątku audio.
- `render_editor <folder>` – zapisuje obrazy okna do PNG.

## Skąd się bierze wygląd

`Source/Hardware.cpp` liczy stal, gałki i szkło piksel po pikselu w rozdzielczości ekranu, raz na rozmiar okna. Grzyb pochodzi z własnego ray-marchera `tools/render_mushroom.cpp`; wynik leży w `Assets/`.
