#include "Core/dspch.hpp"
#include "Domain/CapLabBatch.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace SST::Prototypes::CapLab {
namespace {
std::string Lower(std::string text) {
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    return text;
}
std::string Illumination(const MeasurementMetadata& m) {
    for(const auto& [key,value]:m.metadata_variables)if(Lower(key)=="illumination" || Lower(key)=="light")return value;
    return {};
}
std::string Short(const std::optional<double>& v) {return v?PhysicalText(v):std::string("n/a");}
bool UsableKind(const MeasurementMetadata& m,BatchRule rule,std::string& why) {
    if(rule==BatchRule::CVAutoRange) {
        if(m.kind!="CVSweep"){why="not a raw CV sweep (kind "+m.kind+")";return false;}
        if(!m.area_m2){why="area_m2 missing";return false;}
    } else {
        if(m.kind!="FrequencySweep" || (m.variant!="Cp_Rp" && m.variant!="C_G")){why="not an AS capacitance sweep";return false;}
    }
    return true;
}
}

std::size_t BatchPlan::IncludedCount() const {
    std::size_t n=0;for(const auto& g:groups)for(const auto& i:g.items)n+=i.included;return n;
}
std::vector<MeasurementMetadata> CollectBatchMetadata(const Project& p) {
    std::vector<MeasurementMetadata> out;
    for(const auto& m:p.measurements){auto md=m.metadata;md.id=m.id;md.sample_id=m.sample_id;out.push_back(std::move(md));}
    for(const auto& s:p.sweeps)out.push_back(AnalysisMeasurement(p,s.id,false).metadata);
    return out;
}
void ApplyReplicaPolicy(BatchPlan& plan,ReplicaPolicy policy) {
    plan.policy=policy;
    for(auto& group:plan.groups) {
        for(auto& item:group.items) {
            if(item.note=="excluded by replica policy" || item.note.empty())item.note.clear();
            if(item.temperature_note.rfind("T missing",0)==0){item.included=false;continue;}
            item.included=true;
            if(item.replica_index==0)continue;
            if(policy==ReplicaPolicy::Exclude || (policy==ReplicaPolicy::KeepFirst && item.replica_index>1)){
                item.included=false;item.note="excluded by replica policy";
            }
        }
    }
}
BatchPlan PlanBatch(std::span<const MeasurementMetadata> measurements,BatchRule rule,ReplicaPolicy policy) {
    BatchPlan plan;plan.rule=rule;
    for(const auto& m:measurements) {
        std::string why;
        if(!UsableKind(m,rule,why)){plan.unusable.emplace_back(m.id,why);continue;}
        BatchSeriesKey key;key.sample_id=m.sample_id;key.kind=m.kind;key.variant=m.variant;key.illumination=Illumination(m);
        key.treatment=m.treatment.value_or("");key.amplitude_definition=m.amplitude_definition.value_or("");
        if(rule==BatchRule::ASPeaksGauss)key.bias_V=m.bias_V;else key.frequency_Hz=m.frequency_Hz;
        auto group=std::find_if(plan.groups.begin(),plan.groups.end(),[&](const auto& g){return g.key==key;});
        if(group==plan.groups.end()){plan.groups.push_back({key,{},{},0});group=std::prev(plan.groups.end());}
        BatchPlanItem item;item.measurement_id=m.id;item.temperature_K=m.temperature_K;
        if(m.temperature_K && std::isfinite(*m.temperature_K) && *m.temperature_K>0)
            item.temperature_note=m.temperature_K_source?"T from "+*m.temperature_K_source:"T from metadata";
        else {
            item.temperature_K.reset();item.included=false;
            item.temperature_note="T missing"+(m.suggested_temperature_K?" (file name suggests "+PhysicalText(m.suggested_temperature_K)+" K; confirm it in the import)":std::string{});
            item.note=item.temperature_note;
        }
        group->items.push_back(std::move(item));
    }
    for(auto& group:plan.groups) {
        std::stable_sort(group.items.begin(),group.items.end(),[](const auto& a,const auto& b){
            if(a.temperature_K.has_value()!=b.temperature_K.has_value())return a.temperature_K.has_value();
            return a.temperature_K && *a.temperature_K<*b.temperature_K;});
        for(std::size_t i=0;i<group.items.size();) {
            std::size_t j=i+1;
            while(j<group.items.size() && group.items[i].temperature_K && group.items[j].temperature_K &&
                std::abs(*group.items[j].temperature_K-*group.items[i].temperature_K)<=kBatchReplicaToleranceK)++j;
            if(j-i>1){++group.repeated_temperatures;for(std::size_t k=i;k<j;++k)group.items[k].replica_index=static_cast<int>(k-i)+1;}
            i=j;
        }
        char label[256];
        std::snprintf(label,sizeof(label),"sample %llu / %s%s%s / %s%s",static_cast<unsigned long long>(group.key.sample_id),group.key.kind.c_str(),
            group.key.illumination.empty()?"":(" / light "+group.key.illumination).c_str(),group.key.treatment.empty()?"":(" / "+group.key.treatment).c_str(),
            rule==BatchRule::ASPeaksGauss?"bias ":"f ",rule==BatchRule::ASPeaksGauss?Short(group.key.bias_V).c_str():Short(group.key.frequency_Hz).c_str());
        group.label=label;
        if(group.repeated_temperatures)
            plan.warnings.push_back(group.label+": "+std::to_string(group.repeated_temperatures)+" repeated temperature(s); replicas are separate acquisitions, never averaged");
    }
    if(!plan.unusable.empty())plan.warnings.push_back(std::to_string(plan.unusable.size())+" measurement(s) do not fit this rule and are listed as unusable");
    ApplyReplicaPolicy(plan,policy);
    return plan;
}

const char* BatchStatusName(BatchItemStatus s) {
    switch(s){case BatchItemStatus::Pending:return "pending";case BatchItemStatus::Ready:return "ready";
        case BatchItemStatus::NeedsDecision:return "needs decision";case BatchItemStatus::Refused:return "refused";case BatchItemStatus::Cancelled:return "cancelled";}
    return "?";
}

namespace {
void RunCV(BatchItemResult& item,const AnalysisMeasurementData& m,const BatchRunSettings& s,JobContext& context) {
    auto settings=s.cv;settings.type="CV";settings.measurement_id=m.metadata.id;settings.include("type");settings.include("measurement_id");
    settings.input_revision=s.input_revision;settings.include("input_revision");
    if(settings.cv_range){settings.cv_range->first_row_id=0;settings.cv_range->last_row_id=0;}  // each item picks its own single branch
    if(settings.xd_source!="manual") {
        // The Auto range rule does not evaluate x_d (it needs a per-item AS bias decision); x_d_fit of the record keeps the fit value.
        settings.xd_source="manual";settings.xd_manual_m=1e-6;settings.xd_description=std::string(kBatchWidthPlaceholder);
        settings.include("xd_source");settings.include("xd_manual_m");settings.include("xd_description");
    }
    const auto proposal=SuggestCVRange(m,settings,context);
    if(proposal.status!=CVProposalStatus::Ready || proposal.candidates.empty()) {
        item.status=BatchItemStatus::Refused;item.reason=proposal.reasons.empty()?"no admissible CV window":proposal.reasons.front();return;
    }
    const auto& best=proposal.candidates.front();
    auto result=AnalyzeCV(m,best.settings,{},context);
    result.record.input_revision=s.input_revision;result.record.include("input_revision");
    item.N_m3=result.record.N_m3;item.V_int_V=result.record.V_int_V;item.N_spread_relative=proposal.N_spread_relative;
    item.components=static_cast<int>(proposal.candidates.size());
    if(result.record.status!="valid"){item.status=BatchItemStatus::Refused;item.reason="invalid CV result: "+(result.record.diagnostics.empty()?std::string("nonphysical"):AnalysisDiagnosticMessage(result.record.diagnostics.back()));}
    else if(proposal.candidates.size()>1 && proposal.N_spread_relative>s.max_cv_N_spread){
        item.status=BatchItemStatus::NeedsDecision;
        item.reason="admissible windows disagree: N spread "+std::to_string(100*proposal.N_spread_relative).substr(0,5)+" % over "+std::to_string(proposal.candidates.size())+" windows; choose a window";
    } else {item.status=BatchItemStatus::Ready;item.reason=proposal.candidates.size()>1?"windows agree within the spread limit":"single admissible window";}
    item.result=std::make_shared<const AnalysisResult>(std::move(result));
}
void RunAS(BatchItemResult& item,const AnalysisMeasurementData& m,const BatchRunSettings& s,JobContext& context) {
    auto settings=s.as;settings.type="AS";settings.measurement_id=m.metadata.id;settings.include("type");settings.include("measurement_id");
    if(!settings.peak_detection){settings.peak_detection=ASPeakSettings{};settings.include("peak_detection");}
    if(!settings.gaussian_fit){settings.gaussian_fit=ASGaussianSettings{};settings.include("gaussian_fit");}
    settings.input_revision=s.input_revision;settings.include("input_revision");
    auto result=AnalyzeAS(m,settings,context);
    result.record.input_revision=s.input_revision;result.record.include("input_revision");
    const auto& fit=result.record.gaussian_fit;
    if(!fit || fit->status!="ok" || fit->components.empty()){
        item.status=BatchItemStatus::Refused;
        item.reason=fit?"Gaussian fit "+fit->status+(fit->notes.empty()?std::string{}:": "+fit->notes.front()):"no Gaussian fit";
        item.result=std::make_shared<const AnalysisResult>(std::move(result));return;
    }
    item.components=static_cast<int>(fit->components.size());
    bool allSe=true;
    for(const auto& c:fit->components){item.frequency_Hz.push_back(c.frequency_Hz);
        item.ln_frequency_standard_error.push_back(c.ln_frequency_standard_error.value_or(std::numeric_limits<double>::quiet_NaN()));allSe&=c.ln_frequency_standard_error.has_value();}
    if(!allSe || fit->covariance_status!="available"){item.status=BatchItemStatus::NeedsDecision;item.reason="fitted, but f_t uncertainty unavailable (covariance "+fit->covariance_status+")";}
    else {item.status=BatchItemStatus::Ready;item.reason=std::to_string(item.components)+" component(s) by "+fit->selection;}
    item.result=std::make_shared<const AnalysisResult>(std::move(result));
}
}

BatchRun RunBatch(const BatchPlan& plan,const BatchRunSettings& settings,const BatchMeasurementProvider& provider,JobContext& context) {
    BatchRun run;run.rule=plan.rule;
    std::vector<const BatchPlanItem*> todo;
    for(const auto& g:plan.groups)for(const auto& i:g.items)if(i.included)todo.push_back(&i);
    for(const auto* planned:todo) {
        BatchItemResult item;item.measurement_id=planned->measurement_id;item.temperature_K=planned->temperature_K;item.replica_index=planned->replica_index;
        run.items.push_back(std::move(item));
    }
    for(std::size_t k=0;k<run.items.size();++k) {
        auto& item=run.items[k];
        if(context.IsCancellationRequested()){
            run.cancelled=true;for(std::size_t r=k;r<run.items.size();++r)run.items[r].status=BatchItemStatus::Cancelled;break;
        }
        context.SetStage("Batch item "+std::to_string(k+1)+" / "+std::to_string(run.items.size()));
        try {
            const auto m=provider(item.measurement_id);
            if(plan.rule==BatchRule::CVAutoRange)RunCV(item,m,settings,context);else RunAS(item,m,settings,context);
        } catch(const JobCancelledException&) {
            run.cancelled=true;for(std::size_t r=k;r<run.items.size();++r)run.items[r].status=BatchItemStatus::Cancelled;break;
        } catch(const std::exception& e) {
            item.status=BatchItemStatus::Refused;item.reason=e.what();item.result.reset();
        }
        context.SetProgress(static_cast<float>(k+1)/static_cast<float>(run.items.size()),1);
    }
    for(const auto& i:run.items){run.ready+=i.status==BatchItemStatus::Ready;run.needs_decision+=i.status==BatchItemStatus::NeedsDecision;run.refused+=i.status==BatchItemStatus::Refused;}
    return run;
}
}
