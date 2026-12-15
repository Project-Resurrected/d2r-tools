#pragma once
#include "ground.h"
#include <D2RLPlugin/api.h>
namespace loot {
using Color = D2RL::Overlay::Color;
struct Label {
    std::string text, sound, shape;
    int x, y;
    bool hidden;
    Color ink{1,1,1,1}, fill{0,0,0,.75f}, edge{.4f,.4f,.4f,1}, icon{}, beam{};
    float size{}, width{}, height{};
};
Label describe(const Drop&, const Decision&);
struct Counts { unsigned labels{}, beams{}, icons{}, rejected{}; };
Counts draw(const D2RL::PluginContext*, const D2RL::OverlayService*, const D2RL::Overlay::Frame&,
            const std::vector<Label>&, bool reveal, bool icons, bool beams);
}
