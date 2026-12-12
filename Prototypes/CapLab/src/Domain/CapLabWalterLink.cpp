#include "Core/dspch.hpp"
#include "Domain/CapLabWalterLink.hpp"
#include "Domain/CapLabBatch.hpp"
#include <algorithm>
#include <cmath>

namespace SST::Prototypes::CapLab {
namespace {
std::string Lower(std::string text) {
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    return text;
}
std::string Kelvin(double t){char text[32];std::snprintf(text,sizeof(text),"%.4g K",t);return text;}
struct Verdict {
    bool incompatible=false;
    std::vector<std::string> reasons;
    void Stop(std::string why){incompatible=true;reasons.push_back(std::move(why));}
    void Ask(std::string why){reasons.push_back(std::move(why));}
};
// Treatment / illumination must match for every selected AS measurement (a sample history difference is not a tolerance question).
void CheckConditions(Verdict& v,const MeasurementMetadata& source,const WalterLinkTarget& target) {
    const auto light=IlluminationOf(source);const auto treatment=source.treatment.value_or("");
    for(const auto& item:target.items) {
        if(item.illumination!=light){v.Stop("illumination differs (source '"+light+"', AS '"+item.illumination+"')");return;}
        if(item.treatment!=treatment){v.Stop("sample treatment differs (source '"+treatment+"', AS '"+item.treatment+"')");return;}
    }
}
void CheckTemperature(Verdict& v,std::optional<double> sourceT,const WalterLinkTarget& target,const WalterLinkRules& rules,const char* what) {
    if(!sourceT){v.Ask(std::string(what)+" temperature unknown");return;}
    int off=0;double worst=0;
    for(const auto& item:target.items) {
        if(!item.temperature_K)continue;
        const double d=std::abs(*sourceT-*item.temperature_K);
        if(d>rules.temperature_tolerance_K){++off;worst=std::max(worst,d);}
    }
    if(off)v.Ask(std::string(what)+" measured at "+Kelvin(*sourceT)+"; "+std::to_string(off)+" selected AS temperature(s) differ by up to "+Kelvin(worst)+
        " (tolerance "+Kelvin(rules.temperature_tolerance_K)+", provisional)");
}
std::optional<Id> RecordSample(const AnalysisRecord& a) {
    if(a.sample_id)return a.sample_id;
    if(a.defect.sample_id)return a.defect.sample_id;
    if(!a.inputs.empty())return a.inputs.front().sample_id;
    return std::nullopt;
}
WalterLinkCandidate Finish(WalterLinkRole role,Id id,std::string label,std::optional<double> t,Verdict v) {
    WalterLinkCandidate c;c.role=role;c.id=id;c.label=std::move(label);c.temperature_K=t;c.reasons=std::move(v.reasons);
    c.fit=v.incompatible?WalterLinkFit::Incompatible:c.reasons.empty()?WalterLinkFit::Compatible:WalterLinkFit::Conditional;
    return c;
}
}

std::vector<const WalterLinkCandidate*> WalterLinkProposal::For(WalterLinkRole role) const {
    std::vector<const WalterLinkCandidate*> out;for(const auto& c:candidates)if(c.role==role)out.push_back(&c);return out;
}
const char* WalterLinkRoleName(WalterLinkRole r) {
    switch(r){case WalterLinkRole::CVFit:return "CV fit (V_b, E_F)";case WalterLinkRole::ArrheniusFit:return "Arrhenius fit (zeta)";
        case WalterLinkRole::DLCPFit:return "DLCP fit (x_d at V=0)";case WalterLinkRole::WidthMeasurement:return "Width measurement (CV at AS bias)";}
    return "?";
}
const char* WalterLinkFitName(WalterLinkFit f) {
    switch(f){case WalterLinkFit::Compatible:return "compatible";case WalterLinkFit::Conditional:return "conditional";case WalterLinkFit::Incompatible:return "incompatible";}
    return "?";
}
std::string IlluminationOf(const MeasurementMetadata& m) {
    for(const auto& [key,value]:m.metadata_variables)if(Lower(key)=="illumination" || Lower(key)=="light")return value;
    return {};
}
WalterLinkTarget MakeWalterLinkTarget(std::span<const MeasurementMetadata> selected) {
    WalterLinkTarget target;
    if(!selected.empty())target.sample_id=selected.front().sample_id;
    for(const auto& m:selected) {
        WalterLinkTargetItem item;item.measurement_id=m.id;item.temperature_K=m.temperature_K;item.bias_V=m.bias_V;
        item.treatment=m.treatment.value_or("");item.illumination=IlluminationOf(m);target.items.push_back(std::move(item));
    }
    return target;
}

WalterLinkProposal ProposeWalterLinks(const WalterLinkTarget& target,std::span<const AnalysisRecord> analyses,
    std::span<const MeasurementMetadata> measurements,const WalterLinkRules& rules) {
    WalterLinkProposal out;
    for(const auto& a:analyses) {
        const bool cv=a.type=="CV",arr=a.type=="Arrhenius",dlcp=a.type=="DLCPPolynomial";
        if(!cv && !arr && !dlcp)continue;
        Verdict v;
        const auto sample=RecordSample(a);
        if(a.status!="valid")v.Stop("analysis status is "+a.status);
        if(sample!=target.sample_id)v.Stop("belongs to another sample");
        std::optional<double> t;
        const std::string label=a.type+" #"+std::to_string(a.id);
        if(cv) {
            if(!a.V_b_V || !a.E_F_eV)v.Stop("no V_b / E_F (no Vbi model chosen in lab settings, the material has no N_ref or the CV is invalid)");
            if(!a.inputs.empty()){t=a.inputs.front().temperature_K;CheckConditions(v,a.inputs.front(),target);}
            CheckTemperature(v,t,target,rules,"CV");
            out.candidates.push_back(Finish(WalterLinkRole::CVFit,a.id,label,t,std::move(v)));
        } else if(arr) {
            const auto fit=std::find_if(a.fits.begin(),a.fits.end(),[](const auto& f){return f.model=="omega-T2";});
            if(fit==a.fits.end())v.Stop("no omega-T2 fit: Walter1996 needs zeta [s^-1 K^-2], not the compat prefactor");
            for(const auto& input:a.inputs){CheckConditions(v,input,target);if(v.incompatible)break;}
            if(fit!=a.fits.end() && !v.incompatible) {
                const auto& inv=AnalysisValues(fit->inverse_temperature_K);
                if(!inv.empty()) {
                    const auto [lo,hi]=std::minmax_element(inv.begin(),inv.end());
                    const double tmin=1/ *hi,tmax=1/ *lo;
                    int outside=0;for(const auto& item:target.items)if(item.temperature_K && (*item.temperature_K<tmin-1e-9 || *item.temperature_K>tmax+1e-9))++outside;
                    if(outside)v.Ask(std::to_string(outside)+" selected AS temperature(s) lie outside the fitted range "+Kelvin(tmin)+" to "+Kelvin(tmax)+" (extrapolated zeta)");
                    t=0.5*(tmin+tmax);
                }
                if(fit->dof<=0)v.Ask("two-point fit: no residual degrees of freedom, zeta uncertainty unavailable");
            }
            out.candidates.push_back(Finish(WalterLinkRole::ArrheniusFit,a.id,label,t,std::move(v)));
        } else {
            if(!a.inputs.empty()){t=a.inputs.front().temperature_K;CheckConditions(v,a.inputs.front(),target);}
            CheckTemperature(v,t,target,rules,"DLCP");
            const bool zero=std::any_of(a.groups.begin(),a.groups.end(),[](const auto& g){return g.bias_V && std::abs(*g.bias_V)<=1e-9 && g.x_e_m;});
            if(!zero)v.Ask("no x_e at V=0 in this fit (the width resolver blocks a missing point)");
            out.candidates.push_back(Finish(WalterLinkRole::DLCPFit,a.id,label,t,std::move(v)));
        }
    }
    for(const auto& m:measurements) {
        if(m.kind!="CVSweep" && m.kind!="DLCPProfile" && m.kind!="CV-derived")continue;
        Verdict v;
        if(m.sample_id!=target.sample_id)v.Stop("belongs to another sample");
        CheckConditions(v,m,target);
        CheckTemperature(v,m.temperature_K,target,rules,"CV");
        out.candidates.push_back(Finish(WalterLinkRole::WidthMeasurement,m.id,m.kind+" #"+std::to_string(m.id),m.temperature_K,std::move(v)));
    }
    auto distance=[&](const WalterLinkCandidate& c){
        if(!c.temperature_K)return 1e9;
        double d=0;int n=0;for(const auto& item:target.items)if(item.temperature_K){d+=std::abs(*c.temperature_K-*item.temperature_K);++n;}
        return n?d/n:0.;
    };
    std::stable_sort(out.candidates.begin(),out.candidates.end(),[&](const auto& a,const auto& b){
        if(a.role!=b.role)return a.role<b.role;
        if(a.fit!=b.fit)return a.fit<b.fit;
        return distance(a)<distance(b);
    });
    for(auto role:{WalterLinkRole::CVFit,WalterLinkRole::ArrheniusFit,WalterLinkRole::DLCPFit,WalterLinkRole::WidthMeasurement}) {
        int compatible=0,usable=0;std::optional<Id> only;
        for(const auto& c:out.candidates)if(c.role==role && c.fit!=WalterLinkFit::Incompatible){++usable;compatible+=c.fit==WalterLinkFit::Compatible;only=c.id;}
        out.proposed[role]=compatible==1 && usable==1?only:std::nullopt;
        out.needs_choice[role]=usable>1 || (usable==1 && compatible==0);
    }
    return out;
}

std::string CheckWalterLinkChoice(const WalterLinkProposal& proposal,const WalterLinkChoice& choice) {
    auto check=[&](std::optional<Id> id,WalterLinkRole role)->std::string {
        if(!id)return {};
        for(const auto& c:proposal.candidates)if(c.role==role && c.id==*id)
            return c.fit==WalterLinkFit::Incompatible?std::string(WalterLinkRoleName(role))+" #"+std::to_string(*id)+" refused: "+(c.reasons.empty()?std::string("incompatible"):c.reasons.front()):std::string{};
        return std::string(WalterLinkRoleName(role))+" #"+std::to_string(*id)+" is not a known source";
    };
    for(const auto& message:{check(choice.cv_fit_id,WalterLinkRole::CVFit),check(choice.arrhenius_fit_id,WalterLinkRole::ArrheniusFit),
        check(choice.dlcp_fit_id,WalterLinkRole::DLCPFit),check(choice.xd_measurement_id,WalterLinkRole::WidthMeasurement)})
        if(!message.empty())return message;
    if(choice.dlcp_fit_id && choice.xd_measurement_id)return "choose one width source: DLCP fit or CV measurement";
    return {};
}
void ApplyWalterLink(AnalysisSettings& settings,const WalterLinkChoice& choice) {
    std::string source;
    auto set=[&](Id& field,const char* key,std::optional<Id> value,const char* label){
        if(!value)return;
        field=*value;settings.include(key);source+=(source.empty()?"":"; ")+std::string(label)+" #"+std::to_string(*value);
    };
    set(settings.cv_fit_id,"cv_fit_id",choice.cv_fit_id,"CV fit");
    set(settings.arrhenius_fit_id,"arrhenius_fit_id",choice.arrhenius_fit_id,"Arrhenius fit");
    set(settings.dlcp_fit_id,"dlcp_fit_id",choice.dlcp_fit_id,"DLCP fit");
    if(choice.dlcp_fit_id){settings.xd_source="DLCP";settings.include("xd_source");}
    else if(choice.xd_measurement_id){
        settings.xd_source="CV";settings.include("xd_source");settings.xd_measurement_id=*choice.xd_measurement_id;settings.include("xd_measurement_id");
        source+=(source.empty()?"":"; ")+std::string("width measurement #")+std::to_string(*choice.xd_measurement_id);
    }
    if(!source.empty()){settings.parameter_source="linked approved sources: "+source;settings.include("parameter_source");}
}
WalterLinkProposal ProposeWalterLinks(const Project& p,std::span<const Id> selected,const WalterLinkRules& rules) {
    std::vector<MeasurementMetadata> chosen;
    for(const auto id:selected)chosen.push_back(AnalysisMeasurement(p,id,false).metadata);
    const auto all=CollectBatchMetadata(p);
    return ProposeWalterLinks(MakeWalterLinkTarget(chosen),p.analyses,all,rules);
}
}
