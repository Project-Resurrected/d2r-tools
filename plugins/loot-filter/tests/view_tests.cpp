#include "view.h"
#include <iostream>
using namespace loot;
namespace O=D2RL::Overlay;
static int texts=0;
static O::Result text(const D2RL::PluginContext*,const O::TextRequest* t) noexcept {
    if (t->textLength==0 || t->position.y>1080 || t->position.x>1920) return O::Result::InvalidArgument;
    ++texts;
    return O::Result::Success;
}
template<class T> static O::Result ok(const D2RL::PluginContext*,const T*) noexcept {return O::Result::Success;}

int main() {
    D2RL::OverlayService api{};
    api.drawText=text;
    api.drawRectangle=ok<O::RectangleRequest>;
    api.drawFilledRectangle=ok<O::FilledRectangleRequest>;
    api.drawLine=ok<O::LineRequest>;
    O::Frame f{};
    f.screenWidth=1920;
    f.screenHeight=1080;
    auto p=compile(Json::parse(R"json({"version":3,"rules":[
        {"show":{"conditions":{"code":"r01"},"name":"Rune","dropSound":"Filter01",
          "minimapIcon":{"shape":"star","size":18,"fillColor":"RGBA(0, 255, 0, 1)"},
          "lightBeam":{"color":"RGBA(255, 0, 0, 1)","width":6,"height":100}}},
        {"hide":{"conditions":{"code":"r02"}}}
    ]})json"));
    std::vector<Label> items;
    for (unsigned i=0;i<81;++i) {
        Drop d{i,0,0,{}};
        d.item.code=i==0?"r01":i==1?"r02":"r03";
        items.push_back(describe(d,p.evaluate(d.item)));
    }
    auto counts=draw(nullptr,&api,f,items,false,true,true);
    if (counts.labels!=80 || texts!=80 || counts.rejected || counts.beams!=1 || counts.icons!=1) return 1;
    if (items[0].sound!="Filter01" || items[0].text!="Rune" || !items[1].sound.empty()) return 2;
    counts=draw(nullptr,&api,f,items,true,true,true);
    if (counts.labels!=81 || counts.beams!=1 || counts.icons!=1) return 3;
    counts=draw(nullptr,&api,f,items,false,false,false);
    if (counts.labels!=80 || counts.beams || counts.icons) return 4;
    return 0;
}
