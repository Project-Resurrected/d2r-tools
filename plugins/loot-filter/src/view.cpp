#include "view.h"
#include <cmath>
#include <cstdio>

namespace loot {
namespace O = D2RL::Overlay;
static Color parse(const Json& j, const char* name, Color fallback) {
    if (!j.contains(name) || !j.at(name).is_string()) return fallback;
    float r,g,b,a;
    char tail[2]{};
    auto& s=j.at(name).get_ref<const std::string&>();
    if (sscanf_s(s.c_str(),"RGBA( %f , %f , %f , %f )%1c",&r,&g,&b,&a,tail,2u)!=4 ||
        !(r>=0 && r<=255 && g>=0 && g<=255 && b>=0 && b<=255 && a>=0 && a<=1))
        return fallback;
    return {r/255,g/255,b/255,a};
}

Label describe(const Drop& d,const Decision& result) {
    const auto& i=d.item;
    Label label{};
    label.x=d.dx-d.dy;
    label.y=d.dx+d.dy;
    label.hidden=!result.visible;
    const auto& style=result.style;
    label.text=style.value("name",i.baseName.empty()?i.code:i.baseName);
    if (i.quantity>1) label.text=std::to_string(i.quantity)+(i.code=="gld"?" ":"x ")+label.text;
    if (label.hidden) {
        label.text="[hidden] "+label.text;
        label.ink={.7f,.7f,.7f,1};
        return label;
    }
    if (style.contains("tooltip")) {
        const auto& t=style.at("tooltip");
        label.ink=parse(t,"textColor",label.ink);
        label.fill=parse(t,"backgroundColor",label.fill);
        label.edge=parse(t,"borderColor",label.edge);
    }
    if (result.beam()) {
        const auto& b=style.at("lightBeam");
        label.beam=parse(b,"color",{});
        label.width=b.at("width").get<float>();
        label.height=b.at("height").get<float>();
    }
    if (style.contains("minimapIcon")) {
        const auto& icon=style.at("minimapIcon");
        label.size=std::clamp(icon.value("size",10.f),2.f,48.f);
        label.icon=parse(icon,"fillColor",{1,1,1,1});
        label.shape=icon.value("shape","circle");
    }
    label.sound=style.value("dropSound","");
    return label;
}

Counts draw(const D2RL::PluginContext* ctx,const D2RL::OverlayService* api,const O::Frame& f,
            const std::vector<Label>& items,bool reveal,bool icons,bool beams) {
    Counts count{};
    const float step=std::clamp(f.screenHeight/45,15.f,26.f);
    const int rows=std::max(1,int(f.screenHeight*.79f/step));
    const float column=step*9;
    const float scale=f.screenHeight/1080;
    auto line=[&](float x,float y,float x2,float y2,Color c,float w){
        O::LineRequest r{sizeof(r),0,f.canvas,{x,y},{x2,y2},c,w};
        return api->drawLine(ctx,&r)==O::Result::Success;
    };
    unsigned pos=0;
    for (const auto& item:items) {
        if (item.hidden && !reveal) continue;
        float x=12+(pos/rows)*column, y=step*(2+pos%rows);
        ++pos;
        if (x+column<=f.screenWidth) {
            O::Rect box{x,y,x+column-3,y+step-2};
            O::FilledRectangleRequest bg{sizeof(bg),0,f.canvas,box,item.fill};
            O::RectangleRequest border{sizeof(border),0,f.canvas,box,item.edge,0,1};
            api->drawFilledRectangle(ctx,&bg);
            api->drawRectangle(ctx,&border);
            O::TextRequest text{sizeof(text),0,f.canvas,{x+4,y},item.ink,step*.72f,0,item.text.data(),uint32_t(item.text.size())};
            if (api->drawText(ctx,&text)==O::Result::Success) ++count.labels;
            else ++count.rejected;
        } else ++count.rejected;
        // Approximate isometric projection at normal zoom. No item or game UI state is touched.
        if (beams && item.beam.alpha>0) {
            float bx=f.screenWidth*.5f+item.x*32*scale, by=f.screenHeight*.5f+item.y*16*scale;
            if (bx>0 && bx<f.screenWidth && by>0 && by<f.screenHeight) {
                auto halo=item.beam;
                halo.alpha*=.22f;
                line(bx,by,bx,by-item.height*scale,halo,item.width*scale*2);
                if (line(bx,by,bx,by-item.height*scale,item.beam,item.width*scale)) ++count.beams;
            }
        }
        if (icons && item.icon.alpha>0) {
            // Relative drop radar in the upper right, independent of the game's map zoom.
            float cx=f.screenWidth*.86f+item.x*4*scale, cy=f.screenHeight*.19f+item.y*2*scale;
            auto points=item.shape=="diamond" || item.shape=="kite" ? 4 : item.shape=="star" ? 10 : 16;
            float radius=item.size*.5f*scale;
            float px=cx,py=cy-radius;
            bool ok=true;
            for (int j=1;j<=points;++j) {
                auto angle=j*6.2831853f/points;
                float r=(points==10 && j%2)?radius*.45f:radius;
                float nx=cx+std::sin(angle)*r, ny=cy-std::cos(angle)*r;
                ok &= line(px,py,nx,ny,item.icon,2);
                px=nx; py=ny;
            }
            if (ok) ++count.icons;
        }
    }
    return count;
}
}
