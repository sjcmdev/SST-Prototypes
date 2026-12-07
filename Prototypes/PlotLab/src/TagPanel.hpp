#pragma once
#include "PlotLabDocument.hpp"
#include "TagsYaml.hpp"
namespace SST::Prototypes::PlotLab {
class TagPanel {
public:
    explicit TagPanel(Document& document):doc(document) {}
    void Open(pl::Id);
    void Render();
private:
    Document& doc;
    pl::Id target=0;
    bool open=false,numeric=false,suppressed=false;
    double number=0;
    std::string selected,name,text,unit,useAs,ask,rename,error,legendPattern;
    std::optional<TagsPreview> preview;
    void Select(const std::string&);
    void Apply(pl::TagEdit);
};
}
