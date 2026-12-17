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
