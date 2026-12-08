#pragma once
#include "Storage/CapLabDocument.hpp"
#include "Domain/CapLabPlotStyle.hpp"
namespace SST::Prototypes::CapLab {
inline pl::Id AnalysisSample(const AnalysisRecord &a) {
    if (a.contains("sample_id")) return a.sample_id;
    if (a.contains("defect")) return a.defect.sample_id;
    return a.inputs.at(0).sample_id;
}
inline AnalysisMeasurementData AnalysisMeasurement(const Project &p, pl::Id id, bool includeData = true) {
    AnalysisMeasurementData result;
    std::vector<pl::Id> columns;
    bool storedMeasurement=false;
    for (const auto &m:p.measurements) if (m.id==id) {
        storedMeasurement=true;
        result.metadata=m.metadata; result.metadata.id=id;result.metadata.include("id");
        result.metadata.sample_id=m.sample_id;result.metadata.include("sample_id");
        columns=m.columns; break;
    }
    if (result.empty()) for (const auto &m:p.sweeps) if(m.id==id) {
        result.metadata.id=id;result.metadata.sample_id=m.sample_id;result.metadata.kind="FrequencySweep";result.metadata.variant="Cp_Rp";
        result.metadata.temperature_K=m.temperature_K;result.metadata.names={"f","C","Rp"};result.metadata.units={"Hz","F","Ohm"};
        result.metadata.present={"id","sample_id","kind","variant","temperature_K","names","units"};
        if(includeData){result.metadata.source_rows=std::make_shared<const std::vector<std::size_t>>(p.sources.at(id).rows);result.metadata.include("source_rows");}
        columns={m.frequency,m.capacitance,m.resistance};break;
    }
    if (result.empty()) throw std::runtime_error("Missing analysis measurement.");
    if(const auto source=p.sources.find(id);source!=p.sources.end()) {result.parserOptions=source->second.parserOptions;result.sourceColumns=storedMeasurement?source->second.measurementSourceColumns:source->second.sourceColumns;}
    for (const auto &sample:p.samples) if(result.metadata.sample_id==sample.id) {
        result.metadata.area_m2=sample.area_m2;result.metadata.include("area_m2");result.sampleMetadata=sample.metadata;
    }
    if(includeData) {
        const auto owner=p.engine->objects().at(id);
        result.rowIds=std::shared_ptr<const std::vector<pl::Id>>(owner,&std::get<pl::Worksheet>(owner->data).rows);
        for(auto cid:columns) {
            const auto column=p.engine->objects().at(cid);
            result.columns.emplace_back(column,&std::get<std::vector<double>>(std::get<pl::Column>(column->data).values()));
        }
    }
    return result;
}
inline bool SameAnalysisMeasurement(const Project &p, const AnalysisMeasurementData &input, bool &sameSample) {
    const auto current=AnalysisMeasurement(p,input.metadata.id);
    sameSample=current.metadata.sample_id==input.metadata.sample_id;
    if (current.metadata!=input.metadata || current.sampleMetadata!=input.sampleMetadata || current.parserOptions!=input.parserOptions || !SameSourceColumns(current.sourceColumns,input.sourceColumns) || !input.rowIds || *current.rowIds!=*input.rowIds || current.columns.size()!=input.columns.size()) return false;
    for(std::size_t i=0;i<current.columns.size();++i) if(*current.columns[i]!=*input.columns[i])return false;
    return true;
}
inline void EditDefect(Project &p, const Json &edit) {
    const std::string action=edit.at("action");
    if (action=="create") {
        const auto sample=edit.at("sample_id").get<pl::Id>();
        if (std::none_of(p.samples.begin(),p.samples.end(),[&](const auto &s) {return s.id==sample;})) throw std::runtime_error("Missing sample.");
        DefectRecord record;record.id=p.engine->reserveId();record.sample_id=sample;record.name=edit.at("name");record.present={"id","sample_id","name","points"};p.defects.push_back(std::move(record));
    } else {
        auto it=std::find_if(p.defects.begin(),p.defects.end(),[&](const auto &d) { return d.id==edit.at("defect_id"); });
        if (it==p.defects.end()) throw std::runtime_error("Missing defect.");
        if (action=="delete") p.defects.erase(it);
        else if (action=="rename") it->name=edit.at("name");
        else if (action=="add") {
            auto point=edit.at("point");
            std::optional<std::pair<double,double>> gaussianFt;   // (f_t, SE of ln f) of an AS Gaussian component
            if (point.contains("analysis_id")) {
                const auto source=std::find_if(p.analyses.begin(),p.analyses.end(),[&](const auto &a) {return a.id==point.at("analysis_id");});
                if (source==p.analyses.end() || source->type!="AS" || source->status!="valid") throw std::runtime_error("Stale/missing AS candidate; recalculate AS.");
                bool found=false;
                for (const auto &c : source->candidates) if (c.measurement_id==point.at("measurement_id") && c.row_id==point.at("row_id")) {
                    found=true;
                    if (c.ln_frequency_standard_error && std::isfinite(c.frequency_Hz)) gaussianFt=std::pair<double,double>{c.frequency_Hz,*c.ln_frequency_standard_error};
                }
                if (!found) throw std::runtime_error("Unknown AS candidate.");
            }
            if (!point.at("measurement_id").is_null()) {
                const auto m=AnalysisMeasurement(p,point.at("measurement_id").get<pl::Id>());
                if (m.metadata.sample_id!=it->sample_id || m.metadata.kind!="FrequencySweep") throw std::runtime_error("Invalid point measurement.");
                const auto &rows=*m.rowIds;
                auto row=std::find(rows.begin(),rows.end(),point.at("row_id").get<pl::Id>());
                if (row==rows.end()) throw std::runtime_error("Missing point row.");
                const auto names=m.metadata.names;
                const auto f=std::find(names.begin(),names.end(),"f");
                if (f==names.end() || !m.metadata.temperature_K) throw std::runtime_error("Missing point T/f.");
                point["frequency_Hz"]=m.columns.at(std::distance(names.begin(),f))->at(std::distance(rows.begin(),row));
                point["temperature_K"]=Nullable(m.metadata.temperature_K);
                if (gaussianFt) {point["frequency_Hz"]=gaussianFt->first; point["ln_frequency_standard_error"]=gaussianFt->second;}   // f_t of the component, not the anchor row
            }
            point["id"]=p.engine->reserveId(); point["enabled"]=true;
            DefectPoint value;ReadRecordField(point,value);it->points.push_back(std::move(value));
        } else if (action=="remove" || action=="enable") {
            auto &points=it->points;
            auto point=std::find_if(points.begin(),points.end(),[&](const auto &v) {return v.id==edit.at("point_id");});
            if (point==points.end()) throw std::runtime_error("Missing defect point.");
            if (action=="remove") points.erase(point); else point->enabled=edit.at("enabled").get<bool>();
        } else throw std::runtime_error("Unknown defect edit.");
    }
    Validate(p);
}
inline void DeleteMeasurement(Project &p, pl::Id id) {
    const bool found=std::any_of(p.measurements.begin(),p.measurements.end(),[&](const auto &m) {return m.id==id;}) ||
        std::any_of(p.sweeps.begin(),p.sweeps.end(),[&](const auto &m) {return m.id==id;});
    if (!found) throw std::runtime_error("Missing measurement.");
    // Keep engine objects used by saved graphs; remove the domain input without rebinding IDs.
    p.measurements.erase(std::remove_if(p.measurements.begin(),p.measurements.end(),[&](const auto &m) {return m.id==id;}),p.measurements.end());
    p.sweeps.erase(std::remove_if(p.sweeps.begin(),p.sweeps.end(),[&](const auto &m) {return m.id==id;}),p.sweeps.end());
}
inline void RefreshAnalyses(Project &p) {
    for (auto &a : p.analyses) {
        bool missing = false, stale = false;
        for (const auto &input : p.analysisInputs.at(a.id)) {
            try {
                bool sameSample=false;
                stale |= !SameAnalysisMeasurement(p,input,sameSample);
                missing |= !sameSample;
            }
            catch (const std::exception &) { missing = true; }
        }
        if (const auto snapshot=p.analysisCircuits.find(a.id);snapshot!=p.analysisCircuits.end() && snapshot->second.circuit) {
            bool found=false;
            for (const auto &c : p.circuits) if (c.id==snapshot->second.circuit->id) { found=true; stale |= c!=*snapshot->second.circuit; }
            missing |= !found;
        }
        if (a.contains("defect")) {
            bool found=false;
            for (const auto &d : p.defects) if (d.id==a.defect.id) { found=true; stale |= d!=a.defect; }
            missing |= !found;
        }
        if (a.contains("source_analyses")) for (const auto &source : a.source_analyses) {
            bool found=false;
            for (const auto &current : p.analyses) if (current.id==source.id) {
                found=true; stale |= current!=source || current.status!="valid";
            }
            missing |= !found;
        }
        if (a.contains("historical")) {
            bool found=false;
            for (const auto &h : p.historical) if (h.sample_id==a.historical.sample_id) {found=true; stale |= h!=a.historical;}
            missing |= !found;
        }
        a.status = missing ? "missing_input" : stale ? "stale" : a.computed_status;
    }
}
inline pl::Id AnalysisPlot(Project &p, pl::Id workbook, AnalysisPlotData spec) {
    const std::string &name = spec.name;
    const auto graph = p.engine->reserveId(), layer = p.engine->reserveId();
    pl::Layer l; l.spec.x.label = spec.xLabel; l.spec.y.label = spec.yLabel; l.spec.autoFit = sst::ui::plot::AutoFit::Once;
    l.spec.equalAspect=spec.equalAspect;
    if (spec.logX) l.spec.x.scale=sst::ui::plot::AxisScale::Log10;
    if (spec.logY) l.spec.y.scale=sst::ui::plot::AxisScale::Log10;
    FormatCompareAxes(l.spec);
    std::vector<pl::Object> objects{{graph,p.engine->root(),name,0,pl::Graph{}},{layer,graph,name,0,l}};
    for (auto &curve : spec.curves) {
        auto sheet = p.engine->reserveId(), x = p.engine->reserveId(), y = p.engine->reserveId();
        pl::Worksheet w;
        if (curve.temperature_K) p.sources[sheet].temperatures["temperature_K"]=curve.temperature_K;
        if (curve.integerTemperature) p.sources[sheet].integerTemperatures["temperature_K"]=*curve.integerTemperature;
        for(std::size_t i=0;i<curve.x.size();++i)w.rows.push_back(p.engine->reserveId());
        pl::Column cx,cy;cx.values()=std::move(curve.x);cy.values()=std::move(curve.y);
        cx.role = pl::Role::X; cy.role = pl::Role::Y;
        pl::Plot plot{sheet,x,y}; plot.kind = sst::ui::plot::SeriesKind::LineScatter;
        if (curve.fit) plot.kind=sst::ui::plot::SeriesKind::Line;
        if (curve.candidates) plot.kind=sst::ui::plot::SeriesKind::Scatter;
        plot.style.marker=sst::ui::plot::Marker::Circle;
        plot.style.color=curve.color;
        objects.push_back({sheet,workbook,name,0,std::move(w)});
        objects.push_back({x,sheet,"x",0,std::move(cx)}); objects.push_back({y,sheet,"y",0,std::move(cy)});
        objects.push_back({p.engine->reserveId(),layer,curve.name,0,plot});
    }
    auto op = p.engine->change(name,std::move(objects)); op.apply(*p.engine); return graph;
}
inline void AppendAnalysis(Project &p, AnalysisResult result) {
    auto &record=result.record;
    const auto id=p.engine->reserveId();record.id=id;record.include("id");
    record.inputs.clear();for(const auto& m:result.inputs)record.inputs.push_back(m.metadata);record.include("inputs");
    if(record.contains("x_d") && record.type!="Walter") {
        record.x_d.fit_id=record.type=="DLCPPolynomial" && record.x_d.measurement_id==record.inputs.at(0).id?std::optional(id):std::nullopt;
        record.x_d.include("fit_id");
    }
    record.graphs.clear();record.include("graphs");
    const auto sample=record.contains("sample_id")?record.sample_id:record.inputs.at(0).sample_id;
    for(auto& plot:result.plots) {
        std::size_t i=0;
        for(auto& curve:plot.curves) {
            auto temperature=curve.temperature_K;
            auto integer=curve.integerTemperature;
            if(!temperature) {temperature=record.temperature_K;if(temperature && record.integerFields.contains("temperature_K"))integer=static_cast<std::uint64_t>(*temperature);}
            if(!temperature && !result.inputs.empty()) {
                const auto& m=result.inputs.front().metadata;temperature=m.temperature_K;
                if(temperature && m.integerFields.contains("temperature_K"))integer=static_cast<std::uint64_t>(*temperature);
            }
            if(record.type=="Walter" && i<record.spectra.size()) {
                const auto& spectrum=record.spectra[i];temperature=spectrum.temperature_K;integer.reset();
                if(temperature && spectrum.integerFields.contains("temperature_K"))integer=static_cast<std::uint64_t>(*temperature);
            }
            curve.temperature_K=temperature;curve.integerTemperature=integer;
            if(temperature && (!std::isfinite(*temperature) || *temperature<=0))throw std::runtime_error("Expected positive finite metadata.");
            curve.color=SampleTemperatureColor(sample,temperature);
            if(record.type=="CV" && curve.name=="raw (masks retained)")curve.color={.5f,.5f,.5f,.65f};
            else if(record.type=="CV" && curve.fit)curve.color={.95f,.45f,.1f,1};
            ++i;
        }
        record.graphs.push_back(AnalysisPlot(p,sample,std::move(plot)));
    }
    p.graph=record.graphs.at(0);
    p.analysisInputs[id]=std::move(result.inputs);
    if(result.circuitData.circuit)p.analysisCircuits[id]=std::move(result.circuitData);
    p.analyses.push_back(std::move(record));
}
}
