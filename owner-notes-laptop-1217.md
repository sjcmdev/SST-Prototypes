# Owner notes — laptop, 2026-12-17

Build pod testami: `plmrg1` @ 58e63e0a, PlotLab zbudowany 16.12 08:33
(lapfix1 + kbvs2 + cmdtrace1 + autosave projektu).

## LAP-49 — łączona legenda dla wstawionych osi

> „może można by zrobić aby była łączona legenda?"

Dotyczy sytuacji ze zrzutów: przy jednej i przy dwóch wstawionych osiach.
Zrzuty: `assets/1217/lap49-50-jedna-os.png`, `assets/1217/lap49-50-dwie-osie.png`.

**Do doprecyzowania z właścicielem**: czy „łączona legenda" znaczy
(a) scalenie kilku wstawionych osi w jedną wspólną skalę/pasek, czy
(b) jedną legendę krzywych wspólną dla wszystkich warstw/osi.

## LAP-50 — automatyczne umiejscowienie osi i przeciąganie samej osi

> „trochę problematyczna ta obsługa osi; powinno być tak, że aplikacja sama wykrywa
> czy może wstawić oś w domyślnym miejscu i dopiero jak tak nie może, wstawia przesuniętą;
> nie wiem czym są te pomarańczowe cosie — oś samą powinno się móc przesuwać
> i nie potrzebujemy do tego osobnej kontrolki"

Dwa wymagania:

1. **Auto-umiejscowienie.** Wstawiana oś ma domyślnie trafiać na swoje standardowe
   miejsce. Przesunięcie (offset) stosować tylko wtedy, gdy miejsce jest zajęte —
   wykrywane przez aplikację, nie przez użytkownika.
2. **Brak osobnej kontrolki.** Pomarańczowe pionowe paski z kwadratowymi uchwytami
   (widoczne na obu zrzutach) są nieczytelne — właściciel nie wie, czym są.
   Przeciąganie ma działać na samej osi.

## LAP-51 — insert-axis z zaznaczonego obszaru

> „do narzędzia insert-axis powinno móc się zaznaczyć fragment wykresu i na podstawie
> zaznaczonego obszaru utworzyć osie, które miałyby się pokazywać na wykresie;
> powinno się móc łatwo skalować i przesuwać ten prostokąt zaznaczający, gdzie jesteśmy,
> w jedną i w drugą stronę, tzn. z osi na prostokąt i z prostokąta na osie"

- Zaznaczenie prostokątem fragmentu wykresu tworzy osie dla tego zakresu.
- Prostokąt skalowalny i przesuwalny.
- **Powiązanie dwustronne**: zmiana prostokąta zmienia zakresy osi, zmiana osi
  przesuwa/skaluje prostokąt.

## Powiązanie z checklistą

Wszystkie trzy dopisane do PL-79 („Edytory osi w stylu Origin i edytor legendy")
w arkuszu testów. PL-79 był FAIL w poprzedniej rundzie (LAP-37/40/41/43/46) —
retest na tym buildzie jeszcze nie zrobiony.

---

# Runda 2 — LAP-52..67

## Explorer i okna dialogowe

**LAP-52** (PL-17) — multi-select w Folder Contents nadal chyba nie działa, a
podświetlenie zaznaczonych elementów jest nieczytelne. Osobno od samego
zaznaczania: ma być jasne i widoczne, co jest zaznaczone.

**LAP-53** (PL-18) — okno `Confirm deletion`
(`assets/1217/lap53-confirm-deletion.png`): domyślny przycisk ma być od razu
zaznaczony, strzałki mają przełączać między przyciskami, Enter zatwierdzać.

**LAP-64** — klik przechodzi pod popup. Gdy otwarty jest popup (Legend
properties, Axes properties) i kursor wyjedzie nad worksheet, kliknięcia trafiają
do worksheetu zamiast do popupu. Popup nie trzyma wejścia.

**LAP-67** — wszędzie, gdzie to ma sens, ma działać zaznaczanie Ctrl/Shift.

## Arkusz

**LAP-59** — REGRESJA: po Ctrl+D aplikacja nie pyta, ile kolumn dodać.

**LAP-60** (PL-66) — zniknęła ikonka drag-drop wykresu z paska zaznaczenia
(`assets/1217/lap60-brak-ikony-drag-drop.png`).

**LAP-63** — domyślny kolor zaznaczenia ma być głównym kolorem aplikacji,
tak jak już jest w worksheet.

## Wykres — obiekty

**LAP-54** (PL-75) — panel `Rectangle` (`assets/1217/lap54-rectangle-slider.png`):
slidery skaczą, przy małym ruchu wartość leci zdecydowanie za szybko.

**LAP-56** (PL-75) — REGRESJA/niezałatane: Ctrl+Shift+</> na tekście nadal nie
zmienia rozmiaru. lapfix1 deklarował LAP-36 jako naprawione.

**LAP-66** (PL-75) — brak curved-arrow, curved-line i rounded-rectangle.

## Wykres — wygląd i osie

**LAP-55** (PL-70) — Ctrl+kółko ma przybliżać i oddalać wykres. Do tego skrót na
automatyczne fit-plot-to-window-size; coś takiego już kiedyś było.

**LAP-57** — styl legendy: ten z lewej na `assets/1217/lap57-legend-style.png`
(ramka, przezroczyste tło) podoba się właścicielowi i ma być domyślny.

**LAP-61** — domyślnie axis labels i titles mają być większe
(`assets/1217/lap61-rozmiar-opisow-osi.png`).

**LAP-58** — pionowe zakładki panelu Colours/Curves wyglądają źle i są ucięte
(`assets/1217/lap58-tabs-zle.png`); mają wyglądać jak wzorzec
`assets/1217/lap58-tabs-wzorzec.png` (Item / Tool / View / Animation).

## Plot Details

**LAP-62** (PL-77) — potrzebny edytor grup wykresów wzorowany na Origin.

**LAP-65** (PL-77) — „dalej w Plot Details jest coś takiego"
(`assets/1217/lap65-plot-details-group.png`). DO DOPRECYZOWANIA: na zrzucie
widać zakładkę Group z Increment/Subgroup/Order oraz nachodzące na siebie
przyciski na dole (Workbook/Undo/Redo/OK/Cancel vs „...default"). Nie wiadomo,
która z tych rzeczy jest uwagą.
