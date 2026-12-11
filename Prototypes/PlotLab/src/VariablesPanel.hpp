#pragma once
#include "PlotLabDocument.hpp"
#include <optional>

namespace SST::Prototypes::PlotLab {
// Sheet variables of the active worksheet (Name | Value | Unit | Source | Used by) and a lookup preview.
// Edits go through the typed worksheet commands, so each committed change is one Undo step.
class VariablesPanel {
public:
    explicit VariablesPanel(Document& document):doc(document) {}
    void Open() { open = true; }
    void Render();
private:
    Document& doc;
    bool open = false;
    std::string error;
    pl::Id dragging = 0;
    double dragValue = 0;
    // Lookup preview inputs and the cached result (recomputed only when an input or the column changes).
    std::size_t column = 0;
    double x = 0, atol = 0, rtol = 0;
    int wanted = 1;
    struct Cache { pl::Id column = 0; std::uint64_t revision = ~std::uint64_t{}; double x = 0, atol = 0, rtol = 0; int wanted = 0; pl::ColumnLookup result; };
    std::optional<Cache> cache;
    void Apply(const pl::SetVariable&);
    void Remove(pl::Id sheet, pl::Id variable);
};
}
