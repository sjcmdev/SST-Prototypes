#pragma once
#include "PlotSnapshot.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <algorithm>
#include <cstring>
#include <limits>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#ifdef GetJob
#undef GetJob
#endif
#pragma comment(lib,"gdiplus.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"gdi32.lib")

namespace SST::PlotClipboard {
using Snapshot=PlotSnapshot;
using Json=nlohmann::json;
inline void ValidateText(const std::string& text) {
    if(std::any_of(text.begin(),text.end(),[](unsigned char c){return c<32 && c!='\t' && c!='\n' && c!='\r';}) ||
       text.find("\xef\xbf\xbe")!=std::string::npos || text.find("\xef\xbf\xbf")!=std::string::npos ||
       (!text.empty() && !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0)))throw std::invalid_argument("Plot labels require valid UTF-8 without control characters");
}
inline void ValidateSnapshot(const Snapshot& s) {
    ValidateText(s.title);ValidateText(s.fontFamily);ValidateText(s.fontFile);ValidateText(s.spec.x.label);ValidateText(s.spec.y.label);
    const std::array<double,4> r{s.ranges.minX,s.ranges.maxX,s.ranges.minY,s.ranges.maxY};
    if(!std::all_of(r.begin(),r.end(),[](double v){return std::isfinite(v);}) || r[0]>=r[1] || r[2]>=r[3] ||
       !std::isfinite(s.fontSizePt) || s.fontSizePt<=0 || s.fontSizePt>500 ||
       int(s.spec.x.scale)>1 || int(s.spec.y.scale)>1 ||
       (s.spec.x.scale==sst::ui::plot::AxisScale::Log10 && r[0]<=0) ||
       (s.spec.y.scale==sst::ui::plot::AxisScale::Log10 && r[2]<=0))throw std::invalid_argument("Unsupported or invalid plot axes");
    for(const auto& a:s.series) {
        ValidateText(a.label);
        if(a.x.size()!=a.y.size() || (!a.yError.empty() && a.yError.size()!=a.x.size()) || int(a.kind)<0 || int(a.kind)>3 || int(a.style.marker)<0 || int(a.style.marker)>6 ||
           !std::isfinite(a.style.lineWidthPt) || a.style.lineWidthPt>100 || !std::isfinite(a.style.markerSizePt) || a.style.markerSizePt>100 || !std::isfinite(a.style.errorCapPt) || a.style.errorCapPt>100)throw std::invalid_argument("Invalid plot series");
        for(const auto& colour:{a.style.color,a.style.markerFill,a.style.markerOutline})for(float v:colour)if(!std::isfinite(v) || v< -1 || v>1)throw std::invalid_argument("Invalid plot colour");
    }
    for(const auto& a:s.axes){ValidateText(a.label);for(const auto& t:a.ticks)ValidateText(t.label);if(a.enabled && (!std::isfinite(a.min) || !std::isfinite(a.max) || a.min>=a.max || !std::isfinite(a.datum) || std::abs(a.datum)>10 || (a.log && a.min<=0)))throw std::invalid_argument("Invalid captured axis");}
    for(const auto& t:s.xTicks)ValidateText(t.label);for(const auto& t:s.yTicks)ValidateText(t.label);for(const auto& a:s.annotations)ValidateText(a.text);for(const auto& a:s.bars)ValidateText(a.label);
    if(!s.seriesAxes.empty() && s.seriesAxes.size()!=s.series.size())throw std::invalid_argument("Missing series axes");
    if(!s.seriesDashed.empty() && s.seriesDashed.size()!=s.series.size())throw std::invalid_argument("Missing series line styles");
    for(const auto& a:s.seriesAxes)if(a[0]<0 || a[0]>2 || a[1]<3 || a[1]>5)throw std::invalid_argument("Invalid series axes");
    for(const auto& a:s.bars){if(a.xAxis<0 || a.xAxis>2 || a.yAxis<3 || a.yAxis>5 || !std::isfinite(a.width) || a.width<=0)throw std::invalid_argument("Invalid bars");for(float v:a.colour)if(!std::isfinite(v) || v<0 || v>1)throw std::invalid_argument("Invalid bar colour");}
    for(const auto& rect:{s.plotRect,s.legendRect})for(double v:rect)if(!std::isfinite(v) || std::abs(v)>10)throw std::invalid_argument("Invalid plot layout");
    for(const auto& a:s.annotations)if(!std::isfinite(a.x) || !std::isfinite(a.y) || std::abs(a.x)>100 || std::abs(a.y)>100)throw std::invalid_argument("Invalid annotation");
}
struct Settings {
    int format=0,units=0,quality=90;
    float width=1200,height=900,dpi=300;
    bool asShown=true,transparent=false;
};
inline void Validate(const Settings& s) {
    if(s.format<0 || s.format>3 || s.units<0 || s.units>2 || s.quality<1 || s.quality>100 ||
       !std::isfinite(s.width) || !std::isfinite(s.height) || !std::isfinite(s.dpi) ||
       s.width<=0 || s.height<=0 || s.dpi<36 || s.dpi>2400)
        throw std::invalid_argument("Invalid copy settings");
}
// Persistence and clipboard/file adapters only. Never use this to pass a snapshot to a C++ consumer.
inline Json WriteSettings(const Settings& s) {return {{"format",s.format},{"units",s.units},{"quality",s.quality},{"width",s.width},{"height",s.height},{"dpi",s.dpi},{"as_shown",s.asShown},{"transparent",s.transparent}};}
inline Settings ReadSettings(const Json& j) {
    Settings s;if(j.is_null())return s;
    s.format=j.value("format",0);s.units=j.value("units",0);s.quality=j.value("quality",90);
    s.width=j.value("width",1200.f);s.height=j.value("height",900.f);s.dpi=j.value("dpi",300.f);
    s.asShown=j.value("as_shown",true);s.transparent=j.value("transparent",false);Validate(s);return s;
}
inline Json Encode(const Snapshot& s) {
    Json lines=Json::array(),xt=Json::array(),yt=Json::array(),axes=Json::array(),bars=Json::array(),annotations=Json::array();
    for(const auto& a:s.series)lines.push_back({{"plot",a.plot},{"label",a.label},{"x",a.x},{"y",a.y},{"y_error",a.yError},{"kind",int(a.kind)},
        {"colour",a.style.color},{"fill",a.style.markerFill},{"outline",a.style.markerOutline},{"marker",a.style.marker},{"line_pt",a.style.lineWidthPt},{"marker_pt",a.style.markerSizePt},{"cap_pt",a.style.errorCapPt},{"legend",a.style.legend}});
    for(const auto& t:s.xTicks)xt.push_back({t.value,t.label,t.major});
    for(const auto& t:s.yTicks)yt.push_back({t.value,t.label,t.major});
    for(const auto& a:s.axes){Json ticks=Json::array();for(const auto& t:a.ticks)ticks.push_back({t.value,t.label,t.major});axes.push_back({{"enabled",a.enabled},{"vertical",a.vertical},{"opposite",a.opposite},{"log",a.log},{"inverted",a.inverted},{"grid",a.grid},{"min",a.min},{"max",a.max},{"datum",a.datum},{"label",a.label},{"ticks",ticks}});}
    for(const auto& a:s.bars)bars.push_back({a.x,a.y,a.width,a.xAxis,a.yAxis,a.colour,a.label});
    for(const auto& a:s.annotations)annotations.push_back({a.x,a.y,a.text});
    return {{"sst_plot",1},{"project",s.project},{"graph",s.graph},{"revision",s.revision},{"width_mm",s.widthMm},{"height_mm",s.heightMm},
        {"font",s.fontFamily},{"font_file",s.fontFile},{"font_pt",s.fontSizePt},{"ranges",{s.ranges.minX,s.ranges.maxX,s.ranges.minY,s.ranges.maxY}},
        {"x_label",s.spec.x.label},{"y_label",s.spec.y.label},{"x_log",int(s.spec.x.scale)},{"y_log",int(s.spec.y.scale)},
        {"x_grid",s.spec.x.grid},{"y_grid",s.spec.y.grid},{"legend",s.spec.legend.visible},{"legend_outside",s.spec.legend.outside},
        {"x_ticks",xt},{"y_ticks",yt},{"series",lines},{"axes",axes},{"series_axes",s.seriesAxes},{"series_dashed",s.seriesDashed},{"bars",bars},{"annotations",annotations},{"plot_rect",s.plotRect},{"legend_rect",s.legendRect},{"title",s.title}};
}
inline std::vector<double> ReadValues(const Json& values){if(!values.is_array())throw std::invalid_argument("Plot columns require numeric arrays");std::vector<double> out;out.reserve(values.size());for(const auto& value:values)out.push_back(value.is_null()?std::numeric_limits<double>::quiet_NaN():value.get<double>());return out;}
inline std::shared_ptr<const Snapshot> Decode(const Json& j) {
    if(j.at("sst_plot")!=1)throw std::invalid_argument("Unsupported SST plot version");
    auto s=std::make_shared<Snapshot>();s->project=j.at("project");s->graph=j.at("graph");s->revision=j.at("revision");
    s->widthMm=j.at("width_mm");s->heightMm=j.at("height_mm");s->fontFamily=j.at("font");s->fontFile=j.at("font_file");s->fontSizePt=j.at("font_pt");
    const auto r=j.at("ranges").get<std::array<double,4>>();s->ranges={r[0],r[1],r[2],r[3]};
    if(!std::isfinite(s->widthMm) || !std::isfinite(s->heightMm) || s->widthMm<=0 || s->heightMm<=0 ||
       !std::isfinite(s->fontSizePt) || s->fontSizePt<=0 || s->fontSizePt>500 ||
       !std::all_of(r.begin(),r.end(),[](double v){return std::isfinite(v);}) || r[0]>=r[1] || r[2]>=r[3])throw std::invalid_argument("Invalid plot bounds");
    s->spec.x.label=j.at("x_label");s->spec.y.label=j.at("y_label");
    const int xl=j.at("x_log"),yl=j.at("y_log");
    if(xl<0 || xl>1 || yl<0 || yl>1)throw std::invalid_argument("Invalid axis scale");
    s->spec.x.scale=decltype(s->spec.x.scale)(xl);s->spec.y.scale=decltype(s->spec.y.scale)(yl);
    s->spec.x.grid=j.at("x_grid");s->spec.y.grid=j.at("y_grid");s->spec.legend.visible=j.at("legend");s->spec.legend.outside=j.at("legend_outside");
    for(const auto& t:j.at("x_ticks"))s->xTicks.push_back({t.at(0),t.at(1),t.at(2)});
    for(const auto& t:j.at("y_ticks"))s->yTicks.push_back({t.at(0),t.at(1),t.at(2)});
    for(const auto& a:j.at("series")) {
        auto& out=s->series.emplace_back();out.plot=a.at("plot");out.label=a.at("label");out.x=ReadValues(a.at("x"));out.y=ReadValues(a.at("y"));out.yError=ReadValues(a.at("y_error"));
        if(out.x.size()!=out.y.size() || (!out.yError.empty() && out.yError.size()!=out.x.size()))throw std::invalid_argument("Plot series size mismatch");
        out.kind=decltype(out.kind)(a.at("kind").get<int>());out.style.color=a.at("colour").get<decltype(out.style.color)>();
        out.style.markerFill=a.at("fill").get<decltype(out.style.markerFill)>();out.style.markerOutline=a.at("outline").get<decltype(out.style.markerOutline)>();
        out.style.marker=a.at("marker");out.style.lineWidthPt=a.at("line_pt");out.style.markerSizePt=a.at("marker_pt");out.style.errorCapPt=a.value("cap_pt",-1.f);out.style.legend=a.at("legend");
    }
    if(j.contains("axes")){if(j.at("axes").size()!=6)throw std::invalid_argument("Expected six plot axes");for(int i=0;i<6;++i){auto& a=s->axes[i];const auto& v=j.at("axes").at(i);a.enabled=v.at("enabled");a.vertical=v.at("vertical");a.opposite=v.at("opposite");a.log=v.at("log");a.inverted=v.at("inverted");a.grid=v.at("grid");a.min=v.at("min");a.max=v.at("max");a.datum=v.at("datum");a.label=v.at("label");for(const auto& t:v.at("ticks"))a.ticks.push_back({t.at(0),t.at(1),t.at(2)});}}
    s->seriesAxes=j.value("series_axes",std::vector<std::array<int,2>>{});s->plotRect=j.value("plot_rect",s->plotRect);s->legendRect=j.value("legend_rect",s->legendRect);s->title=j.value("title",std::string{});
    s->seriesDashed=j.value("series_dashed",std::vector<bool>{});
    if(j.contains("bars"))for(const auto& a:j.at("bars"))s->bars.push_back({a.at(0),a.at(1),a.at(2),a.at(3),a.at(4),a.at(5).get<std::array<float,4>>(),a.at(6)});
    if(j.contains("annotations"))for(const auto& a:j.at("annotations"))s->annotations.push_back({a.at(0),a.at(1),a.at(2)});
    ValidateSnapshot(*s);return s;
}
inline UINT PrivateFormat(){return RegisterClipboardFormatW(L"SemiconductorStudio.Plot.v1");}
inline UINT PngFormat(){return RegisterClipboardFormatW(L"PNG");}
inline UINT SvgFormat(){return RegisterClipboardFormatW(L"image/svg+xml");}
inline std::wstring Wide(const std::string& s) {
    const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    if(n==0 && !s.empty())throw std::invalid_argument("Invalid UTF-8 plot label");
    std::wstring out(n,L' ');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),out.data(),n);return out;
}
inline std::string Escape(std::string s) {
    std::string out;for(char c:s)switch(c){case '&':out+="&amp;";break;case '<':out+="&lt;";break;case '>':out+="&gt;";break;case '"':out+="&quot;";break;default:out+=c;}return out;
}
inline void Check(Gdiplus::Status status){if(status!=Gdiplus::Ok)throw std::runtime_error("Windows plot renderer failed ("+std::to_string(status)+")");}
struct Runtime {
    ULONG_PTR token=0;
    Runtime(){Gdiplus::GdiplusStartupInput input;Check(Gdiplus::GdiplusStartup(&token,&input,nullptr));}
    ~Runtime(){Gdiplus::GdiplusShutdown(token);}
};
inline void Init(){static Runtime runtime;}
inline std::pair<int,int> Dimensions(const Snapshot& s,const Settings& o) {
    Validate(o);
    const double factor=o.units==0?1:o.units==1?o.dpi/2.54:o.dpi;
    const double w=o.asShown?s.widthMm*o.dpi/25.4:o.width*factor,h=o.asShown?s.heightMm*o.dpi/25.4:o.height*factor;
    if(!std::isfinite(w) || !std::isfinite(h) || w<32 || h<32 || w>16000 || h>16000 || w*h>64000000)throw std::invalid_argument("Image dimensions require 32..16000 pixels, at most 64 megapixels");
    return {int(std::lround(w)),int(std::lround(h))};
}
struct Canvas {
    Gdiplus::Graphics& g;std::string svg;double fontPx;bool emitSvg=true;
    static Gdiplus::Color Colour(const std::array<float,4>& c){return {BYTE((c[3]<0?1:std::clamp(c[3],0.f,1.f))*255),BYTE(std::clamp(c[0],0.f,1.f)*255),BYTE(std::clamp(c[1],0.f,1.f)*255),BYTE(std::clamp(c[2],0.f,1.f)*255)};}
    static std::string Css(const std::array<float,4>& c){return "rgb("+std::to_string(int(std::clamp(c[0],0.f,1.f)*255))+","+std::to_string(int(std::clamp(c[1],0.f,1.f)*255))+","+std::to_string(int(std::clamp(c[2],0.f,1.f)*255))+")";}
    void Line(double x,double y,double xx,double yy,const std::array<float,4>& c,double width=1,double dashUnit=0,double offset=0) {
        Gdiplus::Pen pen(Colour(c),float(width));if(dashUnit>0){const Gdiplus::REAL pattern[]={float(7*dashUnit/width),float(4*dashUnit/width)};Check(pen.SetDashPattern(pattern,2));Check(pen.SetDashOffset(float(offset/width)));}Check(g.DrawLine(&pen,float(x),float(y),float(xx),float(yy)));
        if(emitSvg)svg+="<path d=\"M"+std::to_string(x)+" "+std::to_string(y)+"L"+std::to_string(xx)+" "+std::to_string(yy)+"\" fill=\"none\" stroke=\""+Css(c)+"\" stroke-opacity=\""+std::to_string(c[3]<0?1:c[3])+"\" stroke-width=\""+std::to_string(width)+"\""+(dashUnit>0?" stroke-dasharray=\""+std::to_string(7*dashUnit)+" "+std::to_string(4*dashUnit)+"\" stroke-dashoffset=\""+std::to_string(-offset)+"\"":"")+"/>";
    }
    void Rectangle(double x,double y,double width,double height,const std::array<float,4>& colour) {
        Gdiplus::SolidBrush brush(Colour(colour));Check(g.FillRectangle(&brush,float(x),float(y),float(width),float(height)));
        if(emitSvg)svg+="<rect x=\""+std::to_string(x)+"\" y=\""+std::to_string(y)+"\" width=\""+std::to_string(width)+"\" height=\""+std::to_string(height)+"\" fill=\""+Css(colour)+"\" fill-opacity=\""+std::to_string(std::clamp(colour[3],0.f,1.f))+"\"/>";
    }
    void Circle(double x,double y,double radius,const std::array<float,4>& fill,const std::array<float,4>& outline) {
        Gdiplus::SolidBrush brush(Colour(fill));Gdiplus::Pen pen(Colour(outline),1);Check(g.FillEllipse(&brush,float(x-radius),float(y-radius),float(2*radius),float(2*radius)));Check(g.DrawEllipse(&pen,float(x-radius),float(y-radius),float(2*radius),float(2*radius)));
        if(emitSvg)svg+="<circle cx=\""+std::to_string(x)+"\" cy=\""+std::to_string(y)+"\" r=\""+std::to_string(radius)+"\" fill=\""+Css(fill)+"\" fill-opacity=\""+std::to_string(fill[3]<0?1:fill[3])+"\" stroke=\""+Css(outline)+"\"/>";
    }
    void Text(double x,double y,const std::string& text,bool centre=false,bool right=false,bool vertical=false) {
        Gdiplus::Font font(L"Arial",float(fontPx),Gdiplus::FontStyleRegular,Gdiplus::UnitPixel);Gdiplus::SolidBrush brush(Gdiplus::Color::Black);
        Gdiplus::StringFormat f;f.SetAlignment(centre?Gdiplus::StringAlignmentCenter:right?Gdiplus::StringAlignmentFar:Gdiplus::StringAlignmentNear);
        const auto state=g.Save();if(vertical){g.TranslateTransform(float(x),float(y));g.RotateTransform(-90);}
        const auto t=Wide(text);const auto status=g.DrawString(t.c_str(),int(t.size()),&font,Gdiplus::PointF(vertical?0.f:float(x),vertical?0.f:float(y)),&f,&brush);g.Restore(state);Check(status);
        if(emitSvg)svg+="<text x=\""+std::to_string(x)+"\" y=\""+std::to_string(y+fontPx)+"\" font-family=\"Arial\" font-size=\""+std::to_string(fontPx)+"\""+(centre?" text-anchor=\"middle\"":right?" text-anchor=\"end\"":"")+(vertical?" transform=\"rotate(-90 "+std::to_string(x)+" "+std::to_string(y)+")\"":"")+">"+Escape(text)+"</text>";
    }
};
// One typed geometry walk feeds both vector backends and the offscreen bitmap.
inline std::string Draw(Gdiplus::Graphics& g,const Snapshot& s,int w,int h,const Settings& o,const std::string& metadata,bool emitSvg=true) {
    Check(g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias));
    const bool layout=s.plotRect[2]>s.plotRect[0] && s.plotRect[3]>s.plotRect[1];
    const double f=std::max(8.,s.fontSizePt*o.dpi/72.),l=layout?s.plotRect[0]*w:f*7,t=layout?s.plotRect[1]*h:f*2,r=layout?s.plotRect[2]*w:w-f*2,b=layout?s.plotRect[3]*h:h-f*5;
    if(r<=l || b<=t)throw std::invalid_argument("Image is too small for plot labels at this DPI");
    Canvas c{g,"",f,emitSvg};const std::array<float,4> black{0,0,0,1},grid{.85f,.85f,.85f,1};
    if(emitSvg)c.svg="<svg xmlns=\"http://www.w3.org/2000/svg\" width=\""+std::to_string(w*25.4/o.dpi)+"mm\" height=\""+std::to_string(h*25.4/o.dpi)+"mm\" viewBox=\"0 0 "+std::to_string(w)+" "+std::to_string(h)+"\"><metadata id=\"sst-plot\">"+Escape(metadata)+"</metadata>";
    Check(g.Clear(o.transparent && o.format!=1?Gdiplus::Color::Transparent:Gdiplus::Color::White));
    if(emitSvg && (!o.transparent || o.format==1))c.svg+="<rect width=\"100%\" height=\"100%\" fill=\"white\"/>";
    const auto coord=[](double v,double lo,double hi,bool log){if(log){if(v<=0 || lo<=0 || hi<=0)return std::numeric_limits<double>::quiet_NaN();v=std::log10(v);lo=std::log10(lo);hi=std::log10(hi);}return (v-lo)/(hi-lo);};
    const auto xx=[&](double v,int axis=0){const auto& a=s.axes[axis];double q=a.enabled?coord(v,a.min,a.max,a.log):coord(v,s.ranges.minX,s.ranges.maxX,s.spec.x.scale==sst::ui::plot::AxisScale::Log10);if(a.inverted)q=1-q;return l+(r-l)*q;};
    const auto yy=[&](double v,int axis=3){const auto& a=s.axes[axis];double q=a.enabled?coord(v,a.min,a.max,a.log):coord(v,s.ranges.minY,s.ranges.maxY,s.spec.y.scale==sst::ui::plot::AxisScale::Log10);if(a.inverted)q=1-q;return b-(b-t)*q;};
    if(layout)for(int i=0;i<6;++i){const auto& a=s.axes[i];if(!a.enabled)continue;const double datum=a.datum*(a.vertical?w:h),direction=a.opposite?-1:1;
        if(a.vertical){c.Line(datum,t,datum,b,black);for(const auto& tick:a.ticks){const double y=yy(tick.value,i);if(!std::isfinite(y) || y<t || y>b)continue;if(a.grid)c.Line(l,y,r,y,grid);c.Line(datum,y,datum-direction*f*.3,y,black);c.Text(a.opposite?datum+f*.5:datum-f*.5,y-f*.5,tick.label,false,!a.opposite);}c.Text(a.opposite?std::min(double(w)-f,datum+f*3):0,(t+b)/2,a.label,true,false,true);}
        else {c.Line(l,datum,r,datum,black);for(const auto& tick:a.ticks){const double x=xx(tick.value,i);if(!std::isfinite(x) || x<l || x>r)continue;if(a.grid)c.Line(x,t,x,b,grid);c.Line(x,datum,x,datum+direction*f*.3,black);c.Text(x,a.opposite?datum-f*1.5:datum+f*.4,tick.label,true);}c.Text((l+r)/2,a.opposite?std::max(0.,datum-f*3):datum+f*2,a.label,true);}
    }
    if(!layout) {
    for(const auto& tick:s.xTicks){const double x=xx(tick.value);if(!std::isfinite(x) || x<l || x>r)continue;if(s.spec.x.grid)c.Line(x,t,x,b,grid);c.Line(x,b,x,b+f*.3,black);c.Text(x,b+f*.4,tick.label,true);}
    for(const auto& tick:s.yTicks){const double y=yy(tick.value);if(!std::isfinite(y) || y<t || y>b)continue;if(s.spec.y.grid)c.Line(l,y,r,y,grid);c.Line(l-f*.3,y,l,y,black);c.Text(2,y-f*.5,tick.label);}
    c.Line(l,t,r,t,black);c.Line(l,b,r,b,black);c.Line(l,t,l,b,black);c.Line(r,t,r,b,black);
    c.Text((l+r)/2,h-f*2,s.spec.x.label,true);c.Text(2,0,s.spec.y.label);
    }
    if(!s.title.empty())c.Text(w*.5,0,s.title,true);
    Check(g.SetClip(Gdiplus::RectF(float(l),float(t),float(r-l),float(b-t))));
    if(emitSvg)c.svg+="<defs><clipPath id=\"plot\"><rect x=\""+std::to_string(l)+"\" y=\""+std::to_string(t)+"\" width=\""+std::to_string(r-l)+"\" height=\""+std::to_string(b-t)+"\"/></clipPath></defs><g clip-path=\"url(#plot)\">";
    for(std::size_t series=0;series<s.series.size();++series) {const auto& a=s.series[series];const auto axes=series<s.seriesAxes.size()?s.seriesAxes[series]:std::array<int,2>{0,3};double distance=0;
        if(a.x.size()!=a.y.size())throw std::invalid_argument("Plot series size mismatch");
        for(std::size_t i=0;i<a.x.size();++i) {
            const double x=xx(a.x[i],axes[0]),y=yy(a.y[i],axes[1]);if(!std::isfinite(x) || !std::isfinite(y))continue;
            if(a.kind==sst::ui::plot::SeriesKind::Scatter || a.kind==sst::ui::plot::SeriesKind::LineScatter)c.Circle(x,y,std::max(1.,a.style.markerSizePt>0?double(a.style.markerSizePt)*o.dpi/72.:4*o.dpi/96.),a.style.markerFill,a.style.markerOutline);
            if(a.kind==sst::ui::plot::SeriesKind::ErrorBars && i<a.yError.size()){const double lo=yy(a.y[i]-a.yError[i],axes[1]),hi=yy(a.y[i]+a.yError[i],axes[1]),cap=(a.style.errorCapPt>0?a.style.errorCapPt:3)*o.dpi/72.;if(std::isfinite(lo) && std::isfinite(hi)){c.Line(x,lo,x,hi,a.style.color);c.Line(x-cap,lo,x+cap,lo,a.style.color);c.Line(x-cap,hi,x+cap,hi,a.style.color);}}
            if(i && (a.kind==sst::ui::plot::SeriesKind::Line || a.kind==sst::ui::plot::SeriesKind::LineScatter)){const double px=xx(a.x[i-1],axes[0]),py=yy(a.y[i-1],axes[1]);if(std::isfinite(px) && std::isfinite(py)) {
                const double weight=std::max(.5,double(a.style.lineWidthPt)*o.dpi/72.);const bool dashed=series<s.seriesDashed.size() && s.seriesDashed[series];
                if(!dashed)c.Line(px,py,x,y,a.style.color,weight);
                else {const double length=std::hypot(x-px,y-py),unit=o.dpi/96.;c.Line(px,py,x,y,a.style.color,weight,unit,distance);distance=std::isfinite(length)?std::fmod(distance+length,11*unit):0;}
            }else distance=0;}
        }
    }
    for(const auto& a:s.bars){const double x=xx(a.x-a.width/2,a.xAxis),right=xx(a.x+a.width/2,a.xAxis),y=yy(a.y,a.yAxis),zero=yy(s.axes[a.yAxis].log?s.axes[a.yAxis].min:0,a.yAxis);if(std::isfinite(x) && std::isfinite(right) && std::isfinite(y) && std::isfinite(zero))c.Rectangle(std::min(x,right),std::min(y,zero),std::abs(right-x),std::abs(zero-y),a.colour);}
    Check(g.ResetClip());if(emitSvg)c.svg+="</g>";
    if(s.spec.legend.visible){const bool captured=s.legendRect[2]>s.legendRect[0] && s.legendRect[3]>s.legendRect[1];const double x=captured?s.legendRect[0]*w+f*.4:r-f*12;double y=captured?s.legendRect[1]*h+f*.3:t+f;
        for(const auto& a:s.series)if(a.style.legend){c.Line(x,y+f/2,x+f,y+f/2,a.style.color,2);c.Text(x+f*1.4,y,a.label);y+=f*1.3;}
        for(const auto& a:s.bars)if(!a.label.empty()){c.Rectangle(x,y,f,f,a.colour);c.Text(x+f*1.4,y,a.label);y+=f*1.3;}}
    for(const auto& a:s.annotations)c.Text(a.x*w,a.y*h,a.text);
    return emitSvg?c.svg+"</svg>":std::string{};
}
inline CLSID Encoder(const wchar_t* mime) {
    UINT n=0,size=0;Check(Gdiplus::GetImageEncodersSize(&n,&size));std::vector<unsigned char> data(size);
    auto* codecs=reinterpret_cast<Gdiplus::ImageCodecInfo*>(data.data());Check(Gdiplus::GetImageEncoders(n,size,codecs));
    for(UINT i=0;i<n;++i)if(std::wcscmp(codecs[i].MimeType,mime)==0)return codecs[i].Clsid;
    throw std::runtime_error("Windows image encoder unavailable");
}
inline std::vector<unsigned char> Bytes(Gdiplus::Image& image,const wchar_t* mime,int quality=90) {
    IStream* raw=nullptr;if(FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&raw)))throw std::runtime_error("Cannot allocate image stream");
    std::unique_ptr<IStream,void(*)(IStream*)> stream(raw,[](IStream* p){p->Release();});const auto codec=Encoder(mime);
    ULONG q=quality;Gdiplus::EncoderParameters params{};params.Count=1;params.Parameter[0]={Gdiplus::EncoderQuality,1,Gdiplus::EncoderParameterValueTypeLong,&q};
    Check(image.Save(raw,&codec,&params));HGLOBAL block=nullptr;if(FAILED(GetHGlobalFromStream(raw,&block)))throw std::runtime_error("Cannot read image stream");
    STATSTG stat{};if(FAILED(raw->Stat(&stat,STATFLAG_NONAME)))throw std::runtime_error("Cannot read image size");
    const auto* p=static_cast<const unsigned char*>(GlobalLock(block));if(!p)throw std::runtime_error("Cannot lock image stream");
    std::vector<unsigned char> result(p,p+stat.cbSize.QuadPart);GlobalUnlock(block);return result;
}
inline void Big(std::vector<unsigned char>& out,std::uint32_t v){for(int i=3;i>=0;--i)out.push_back(BYTE(v>>(i*8)));}
inline void AddMetadata(std::vector<unsigned char>& png,const std::string& metadata) {
    const std::string prefix("SST plot\0\0\0\0\0",13);std::vector<unsigned char> chunk;Big(chunk,std::uint32_t(prefix.size()+metadata.size()));
    chunk.insert(chunk.end(),{'i','T','X','t'});chunk.insert(chunk.end(),prefix.begin(),prefix.end());chunk.insert(chunk.end(),metadata.begin(),metadata.end());
    std::uint32_t crc=~0u;for(std::size_t i=4;i<chunk.size();++i){crc^=chunk[i];for(int j=0;j<8;++j)crc=(crc>>1)^(0xedb88320u&-(crc&1));}Big(chunk,~crc);
    if(png.size()<12)throw std::runtime_error("Invalid PNG encoder result");png.insert(png.end()-12,chunk.begin(),chunk.end());
}
struct Image {
    int width=0,height=0;std::vector<unsigned char> png,jpeg,dib,dibV5,emf;std::string svg,snapshot;
};
enum class RenderPurpose { Page, Image, Preview, Office, File };
inline Image Render(const Snapshot& s,const Settings& o,RenderPurpose purpose=RenderPurpose::Page,bool pngFallback=false) {
    const bool page=purpose==RenderPurpose::Page,preview=purpose==RenderPurpose::Preview;
    const bool image=purpose==RenderPurpose::Image,file=purpose==RenderPurpose::File,office=purpose==RenderPurpose::Office;
    const bool svg=page || ((image || file) && o.format==2),emf=page || ((image || file || office) && o.format==3);
    const bool png=page || ((image || file || office) && o.format==0) || (office && pngFallback);
    const bool jpeg=(image || file) && o.format==1,dib=page || image || preview,raster=png || jpeg || dib;
    ValidateSnapshot(s);Init();Image out;std::tie(out.width,out.height)=Dimensions(s,o);
    if(page || image || png || svg || emf){out.snapshot=Encode(s).dump();if(out.snapshot.size()>64*1024*1024)throw std::invalid_argument("Editable plot metadata exceeds 64 MiB");}
    if(raster) {
    Gdiplus::Bitmap bitmap(out.width,out.height,PixelFormat32bppARGB);Check(bitmap.SetResolution(o.dpi,o.dpi));
    {Gdiplus::Graphics graphics(&bitmap);if(svg)out.svg=Draw(graphics,s,out.width,out.height,o,out.snapshot);else Draw(graphics,s,out.width,out.height,o,out.snapshot,false);}
    if(png){out.png=Bytes(bitmap,L"image/png");AddMetadata(out.png,out.snapshot);}if(jpeg)out.jpeg=Bytes(bitmap,L"image/jpeg",o.quality);
    if(dib) {
    Gdiplus::Rect rect(0,0,out.width,out.height);Gdiplus::BitmapData data{};Check(bitmap.LockBits(&rect,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data));
    const std::size_t pixels=std::size_t(out.width)*out.height*4;out.dibV5.resize(sizeof(BITMAPV5HEADER)+pixels);auto* header=reinterpret_cast<BITMAPV5HEADER*>(out.dibV5.data());
    header->bV5Size=sizeof(*header);header->bV5Width=out.width;header->bV5Height=-out.height;header->bV5Planes=1;header->bV5BitCount=32;header->bV5Compression=BI_BITFIELDS;header->bV5SizeImage=DWORD(pixels);
    header->bV5RedMask=0xff0000;header->bV5GreenMask=0xff00;header->bV5BlueMask=0xff;header->bV5AlphaMask=0xff000000;header->bV5CSType=LCS_sRGB;
    for(int y=0;y<out.height;++y)std::memcpy(out.dibV5.data()+sizeof(*header)+std::size_t(y)*out.width*4,static_cast<const BYTE*>(data.Scan0)+std::ptrdiff_t(y)*data.Stride,std::size_t(out.width)*4);
    Check(bitmap.UnlockBits(&data));if(preview)return out;out.dib.resize(sizeof(BITMAPINFOHEADER)+pixels);auto* basic=reinterpret_cast<BITMAPINFOHEADER*>(out.dib.data());
    basic->biSize=sizeof(*basic);basic->biWidth=out.width;basic->biHeight=-out.height;basic->biPlanes=1;basic->biBitCount=32;basic->biCompression=BI_RGB;basic->biSizeImage=DWORD(pixels);
    std::memcpy(out.dib.data()+sizeof(*basic),out.dibV5.data()+sizeof(*header),pixels);
    }
    }
    if(!emf && !(svg && !raster))return out;
    HDC dc=GetDC(nullptr);if(!dc)throw std::runtime_error("Cannot acquire display context");
    try {
        Gdiplus::Metafile metafile(dc,Gdiplus::RectF(0,0,float(out.width*25.4/o.dpi),float(out.height*25.4/o.dpi)),Gdiplus::MetafileFrameUnitMillimeter,Gdiplus::EmfTypeEmfOnly);
        {Gdiplus::Graphics g(&metafile);Check(g.SetPageUnit(Gdiplus::UnitPixel));Check(g.ScaleTransform(g.GetDpiX()/o.dpi,g.GetDpiY()/o.dpi));if(emf){HDC record=g.GetHDC();const std::string comment="SST plot:"+out.snapshot;
         const BOOL recorded=record?GdiComment(record,UINT(comment.size()),reinterpret_cast<const BYTE*>(comment.data())):FALSE;
         if(record)g.ReleaseHDC(record);if(!recorded)throw std::runtime_error("Cannot attach EMF plot metadata");}
         if(svg && !raster)out.svg=Draw(g,s,out.width,out.height,o,out.snapshot);else Draw(g,s,out.width,out.height,o,out.snapshot,false);}
        if(!emf){ReleaseDC(nullptr,dc);return out;}
        const HENHMETAFILE handle=metafile.GetHENHMETAFILE();if(!handle)throw std::runtime_error("Cannot create vector EMF");
        out.emf.resize(GetEnhMetaFileBits(handle,0,nullptr));if(out.emf.empty() || !GetEnhMetaFileBits(handle,UINT(out.emf.size()),out.emf.data())){DeleteEnhMetaFile(handle);throw std::runtime_error("Cannot read EMF");}DeleteEnhMetaFile(handle);
        if(out.emf.size()<sizeof(ENHMETAHEADER))throw std::runtime_error("Truncated EMF header");
        // GDI+ can round the frame to display pixels; preserve the requested physical size at this file edge.
        auto* header=reinterpret_cast<ENHMETAHEADER*>(out.emf.data());header->rclFrame={0,0,LONG(std::lround(out.width*2540./o.dpi)),LONG(std::lround(out.height*2540./o.dpi))};
    }catch(...){ReleaseDC(nullptr,dc);throw;}ReleaseDC(nullptr,dc);return out;
}
struct ClipboardLock {
    HWND temporary=nullptr;
    ClipboardLock(){HWND owner=GetActiveWindow();if(!owner){temporary=CreateWindowExW(0,L"STATIC",L"SST Clipboard",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);owner=temporary;}bool opened=false;if(owner)for(int attempt=0;attempt<10 && !(opened=OpenClipboard(owner));++attempt)Sleep(10);if(!opened){if(temporary)DestroyWindow(temporary);throw std::runtime_error("Clipboard is busy; try again");}}
    ~ClipboardLock(){CloseClipboard();if(temporary)DestroyWindow(temporary);}
};
inline void Put(UINT format,std::span<const unsigned char> data) {
    HGLOBAL memory=GlobalAlloc(GMEM_MOVEABLE,data.size());if(!memory)throw std::bad_alloc();void* dest=GlobalLock(memory);
    if(!dest){GlobalFree(memory);throw std::bad_alloc();}std::memcpy(dest,data.data(),data.size());GlobalUnlock(memory);
    if(!SetClipboardData(format,memory)){GlobalFree(memory);throw std::runtime_error("Cannot publish clipboard image");}
}
inline void PutText(UINT format,const std::string& s){Put(format,{reinterpret_cast<const unsigned char*>(s.c_str()),s.size()+1});}
inline void Copy(const Image& image,bool page=true,int format=0) {
    ClipboardLock lock;if(!EmptyClipboard())throw std::runtime_error("Cannot clear clipboard");
    if(page || format==3){HENHMETAFILE emf=SetEnhMetaFileBits(UINT(image.emf.size()),image.emf.data());if(!emf)throw std::runtime_error("Invalid EMF");if(!SetClipboardData(CF_ENHMETAFILE,emf)){DeleteEnhMetaFile(emf);throw std::runtime_error("Cannot publish EMF");}}
    if(page || format==2)PutText(SvgFormat(),image.svg);
    if(page || format==0)Put(PngFormat(),image.png);
    if(!page && format==1){Put(RegisterClipboardFormatW(L"JFIF"),image.jpeg);Put(RegisterClipboardFormatW(L"image/jpeg"),image.jpeg);}
    Put(CF_DIB,image.dib);Put(CF_DIBV5,image.dibV5);PutText(PrivateFormat(),image.snapshot);
}
inline std::shared_ptr<const Snapshot> FromImage(std::span<const unsigned char> data) {
    if(data.size()>64*1024*1024)throw std::invalid_argument("Plot metadata image exceeds 64 MiB");
    if(data.size()>8 && std::memcmp(data.data(),"\x89PNG\r\n\x1a\n",8)==0) {
        for(std::size_t at=8;at+12<=data.size();) {
            std::uint32_t size=0;for(int i=0;i<4;++i)size=(size<<8)|data[at+i];
            if(size>data.size()-at-12)throw std::invalid_argument("Truncated PNG chunk");
            if(size>=13 && std::memcmp(data.data()+at+4,"iTXt",4)==0 && std::memcmp(data.data()+at+8,"SST plot\0\0\0\0\0",13)==0) {
                std::uint32_t crc=~0u;for(std::size_t i=at+4;i<at+8+size;++i){crc^=data[i];for(int bit=0;bit<8;++bit)crc=(crc>>1)^(0xedb88320u&-(crc&1));}
                std::uint32_t expected=0;for(int i=0;i<4;++i)expected=(expected<<8)|data[at+8+size+i];
                if(~crc!=expected)throw std::invalid_argument("Corrupt PNG plot metadata");
                return Decode(Json::parse(data.begin()+at+21,data.begin()+at+8+size));
            }
            at+=size+12;
        }
        return {};
    }
    std::string text(reinterpret_cast<const char*>(data.data()),data.size());
    const auto start=text.find("<metadata id=\"sst-plot\">");if(start==std::string::npos)return {};
    const auto first=start+24,end=text.find("</metadata>",first);if(end==std::string::npos)throw std::invalid_argument("Truncated SVG plot metadata");
    text=text.substr(first,end-first);
    for(const auto& pair:{std::pair{"&quot;","\""},std::pair{"&lt;","<"},std::pair{"&gt;",">"},std::pair{"&amp;","&"}}){std::size_t pos=0;while((pos=text.find(pair.first,pos))!=std::string::npos){text.replace(pos,std::strlen(pair.first),pair.second);pos+=std::strlen(pair.second);}}
    return Decode(Json::parse(text));
}
inline std::shared_ptr<const Snapshot> FromFile(const std::filesystem::path& path) {
    const auto size=std::filesystem::file_size(path);if(size>64*1024*1024)throw std::invalid_argument("Image exceeds 64 MiB");
    std::ifstream file(path,std::ios::binary);if(!file)throw std::runtime_error("Cannot open plot image");std::vector<unsigned char> data(size);file.read(reinterpret_cast<char*>(data.data()),size);if(!file)throw std::runtime_error("Cannot read plot image");return FromImage(data);
}
inline std::shared_ptr<const Snapshot> Read() {
    ClipboardLock lock;UINT format=PrivateFormat();HANDLE h=GetClipboardData(format);
    if(!h){format=PngFormat();h=GetClipboardData(format);}if(!h){format=SvgFormat();h=GetClipboardData(format);}if(!h)return {};
    const SIZE_T size=GlobalSize(h);if(size==0 || size>64*1024*1024)throw std::invalid_argument("Invalid clipboard plot size");
    const char* data=static_cast<const char*>(GlobalLock(h));if(!data)throw std::runtime_error("Cannot read clipboard plot");
    std::vector<unsigned char> bytes(reinterpret_cast<const unsigned char*>(data),reinterpret_cast<const unsigned char*>(data)+size);GlobalUnlock(h);
    if(format!=PrivateFormat())return FromImage(bytes);
    const auto end=std::find(bytes.begin(),bytes.end(),0);return Decode(Json::parse(bytes.begin(),end));
}
inline void Save(const Image& image,const std::filesystem::path& path,int format) {
    if(format<0 || format>3)throw std::invalid_argument("Unknown image format");
    auto temporary=path;temporary+=L".sst-write-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetCurrentThreadId());
    std::ofstream file(temporary,std::ios::binary);if(!file)throw std::runtime_error("Cannot open image destination");
    if(format==2)file.write(image.svg.data(),image.svg.size());else {const auto& data=format==0?image.png:format==1?image.jpeg:image.emf;file.write(reinterpret_cast<const char*>(data.data()),data.size());}
    file.close();if(!file || !MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){std::error_code ignored;std::filesystem::remove(temporary,ignored);throw std::runtime_error("Cannot replace image destination");}
}
}
