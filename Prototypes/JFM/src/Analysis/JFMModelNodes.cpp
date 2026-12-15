#include "Analysis/JFMModelNodes.hpp"
#include <sst/physics/jfm_model.hpp>
#include <sst/physics/coupled_diode.hpp>
#include <algorithm>
#include <functional>
#include <map>
#include <limits>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
constexpr const char* blocks[]={"jfm_2p","jfm_rs","jfm_rsh","jfm_4p","jfm_photo",
    "jfm_rs_photo","jfm_rsh_photo","jfm_5p","jfm_6p","jfm_7p","coupled"};
[[noreturn]] void fail(ErrorCode code,NodeId id,const char* why){throw ModelError(code,id,why);}
Node& node(ModelDefinition& d,NodeId id) {
    auto i=std::find_if(d.nodes.begin(),d.nodes.end(),[&](const auto& n){return n.id==id;});
    if(i==d.nodes.end())fail(ErrorCode::InvalidModel,id,"Unknown node");return *i;
}
NodeId unused(const ModelDefinition& d,bool missing=false) {
    if(missing) {
        std::uint32_t id=UINT32_MAX;
        while(std::any_of(d.nodes.begin(),d.nodes.end(),[&](const auto& n){return n.id==NodeId(id);}))--id;
        return NodeId(id);
    }
    std::uint64_t id=0;for(const auto& n:d.nodes)id=std::max(id,std::uint64_t(n.id)+1);
    while(id<=UINT32_MAX&&std::any_of(d.nodes.begin(),d.nodes.end(),[&](const auto& n){return std::find(n.operands.begin(),n.operands.end(),NodeId(id))!=n.operands.end();}))++id;
    if(id>UINT32_MAX)fail(ErrorCode::Limit,{},"NodeId space exhausted");return NodeId(id);
}
void signatures(ModelDefinition& d) {
    std::map<NodeId,std::size_t> indices;for(std::size_t i=0;i<d.nodes.size();++i)indices.emplace(d.nodes[i].id,i);
    std::vector<unsigned char> state(d.nodes.size());std::vector<std::optional<Signature>> result(d.nodes.size());
    std::function<std::optional<Signature>(NodeId,std::size_t)> visit=[&](NodeId id,std::size_t depth)->std::optional<Signature> {
        if(depth>Limits::depth)fail(ErrorCode::Limit,id,"Node depth limit");
        auto it=indices.find(id);if(it==indices.end())return {};
        auto i=it->second;if(state[i]==1)fail(ErrorCode::Cycle,id,"A link cannot create a cycle");if(state[i]==2)return result[i];
        state[i]=1;auto& n=d.nodes[i];std::vector<Signature> args;bool complete=true;
        for(std::size_t k=0;k<n.operands.size();++k) {
            auto s=visit(n.operands[k],depth+1);
            if(s)args.push_back(*s);
            else {
                complete=false;
                if(n.op==Op::Primitive)for(const auto& p:JFMNodeCatalog())if(p.id==n.primitive&&k<p.inputs.size())args.push_back(p.inputs[k]);
            }
        }
        if(!complete&&n.op==Op::Primitive&&args.size()==JFMNodeArity(n))
            (void)infer_node_signature(n,args,d.inputs,d.parameters,JFMNodeCatalog());
        if(complete&&n.operands.size()==JFMNodeArity(n)) {
            n.signature=infer_node_signature(n,args,d.inputs,d.parameters,JFMNodeCatalog());result[i]=n.signature;
        }
        state[i]=2;return result[i];
    };
    for(const auto& n:d.nodes)(void)visit(n.id,1);
    if(auto s=visit(d.output,1);s&&*s!=d.outputSignature)fail(ErrorCode::Dimension,d.output,"Model output requires A; choose a current output node");
}
}
std::span<const Primitive> JFMNodeCatalog() {
    static const auto catalog=[] {std::vector<Primitive> p;for(auto v:sst::physics::jfmPrimitiveCatalog())p.push_back(v);
        for(auto v:sst::physics::coupledDiodeCatalog())p.push_back(v);return p;}();return catalog;
}
void UpdateJFMNodeSignatures(ModelDefinition& d) {signatures(d);}
const char* JFMNodeName(const Node& n) {
    if(n.op==Op::Primitive){auto p=JFMNodeCatalog();for(std::size_t i=0;i<p.size();++i)if(p[i].id==n.primitive)return blocks[i];return "Unknown block";}
    constexpr const char* ops[]={"Constant","Input","Parameter","Negate","Add","Subtract","Multiply","Divide","exp","expm1","log","log1p","sqrt","pow"};
    return unsigned(n.op)<std::size(ops)?ops[unsigned(n.op)]:"Unknown operation";
}
std::size_t JFMNodeArity(const Node& n) {
    if(n.op==Op::Primitive){for(const auto& p:JFMNodeCatalog())if(p.id==n.primitive&&p.version==n.primitiveVersion)return p.inputs.size();return 0;}
    if(n.op==Op::Negate||(n.op>=Op::Exp&&n.op<=Op::Sqrt))return 1;
    return (n.op>=Op::Add&&n.op<=Op::Divide)||n.op==Op::Pow?2:0;
}
std::string JFMNodePinName(const Node& n,std::size_t pin) {
    if(n.op==Op::Primitive) {
        static const auto labels=[] {
            std::vector<std::vector<std::string>> all;
            for(int i=0;i<11;++i) {
                auto d=i==10?sst::physics::coupledDiodeDefinition():sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin(i));
                std::vector<std::string> names={"V [V]","T [K]"};
                for(const auto& p:d.parameters)names.push_back(p.name+" ["+JFMUnitLabel(p.signature.unit)+"]");all.push_back(std::move(names));
            }return all;
        }();
        for(std::size_t i=0;i<JFMNodeCatalog().size();++i)if(JFMNodeCatalog()[i].id==n.primitive)return labels[i].at(pin);
    }
    return "in "+std::to_string(pin+1);
}
void ApplyJFMNodeEdit(JFMModelDraft& draft,const JFMNodeEdit& e) {
    if(!draft.authoredIR) {
        if(!draft.validRevision||draft.validRevision!=draft.revision)fail(ErrorCode::InvalidModel,e.node,"Resolve the formula draft or undo it before editing nodes");
        draft.authoredIR=draft.ir;
    }
    auto& d=*draft.authoredIR;d.parameters=draft.parameters;
    if(e.action==JFMNodeAction::Add) {
        if(d.nodes.size()>=Limits::nodes)fail(ErrorCode::Limit,e.node,"Node limit");
        if(e.op==Op::Primitive)fail(ErrorCode::InvalidModel,e.node,"Use the block menu");
        Node n;n.id=unused(d);n.op=e.op;n.constant=e.value;n.signature={e.unit};n.operands.assign(JFMNodeArity(n),unused(d,true));d.nodes.push_back(n);
        if(e.op==Op::Parameter)d.nodes.back().parameter=ParameterId(e.pin);
        if(e.op==Op::Input)d.nodes.back().input=e.pin;
    } else if(e.action==JFMNodeAction::AddBlock) {
        if(e.block<0||e.block>10)fail(ErrorCode::UnknownPrimitive,e.node,"Unknown block");
        auto block=e.block==10?sst::physics::coupledDiodeDefinition():sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin(e.block));
        std::map<ParameterId,ParameterId> params;
        for(auto p:block.parameters) {
            auto found=std::find_if(d.parameters.begin(),d.parameters.end(),[&](const auto& q){return q.name==p.name&&q.signature==p.signature;});
            if(found!=d.parameters.end()){params[p.id]=found->id;continue;}
            auto old=p.id;std::uint32_t id=0;for(const auto& q:d.parameters)id=std::max(id,std::uint32_t(q.id)+1);p.id=ParameterId(id);
            while(std::any_of(d.parameters.begin(),d.parameters.end(),[&](const auto& q){return q.name==p.name;}))p.name+="_";
            params[old]=p.id;d.parameters.push_back(p);
        }
        std::map<NodeId,NodeId> ids;
        for(auto n:block.nodes) {
            auto found=std::find_if(d.nodes.begin(),d.nodes.end(),[&](const auto& q){return (n.op==Op::Input&&q.op==n.op&&q.input==n.input)||
                (n.op==Op::Parameter&&q.op==n.op&&q.parameter==params[n.parameter]);});
            if(found!=d.nodes.end()){ids[n.id]=found->id;continue;}
            auto old=n.id;n.id=unused(d);ids[old]=n.id;if(n.op==Op::Parameter)n.parameter=params[n.parameter];
            for(auto& operand:n.operands)operand=ids.at(operand);d.nodes.push_back(std::move(n));
        }
        if(d.nodes.size()>Limits::nodes||d.parameters.size()>Limits::parameters)fail(ErrorCode::Limit,e.node,"Block exceeds document limits");
        draft.parameters=d.parameters;
    } else {
        auto& n=node(d,e.node);
        if(e.action==JFMNodeAction::Connect||e.action==JFMNodeAction::Disconnect) {
            if(e.pin>=JFMNodeArity(n))fail(ErrorCode::Arity,e.node,"Unknown input pin");
            if(e.action==JFMNodeAction::Connect)(void)node(d,e.source);
            n.operands.resize(JFMNodeArity(n),unused(d,true));n.operands[e.pin]=e.action==JFMNodeAction::Connect?e.source:unused(d,true);
        }else if(e.action==JFMNodeAction::Output)d.output=n.id;
        else if(e.action==JFMNodeAction::Constant) {if(n.op!=Op::Constant)fail(ErrorCode::Type,n.id,"Select a constant node");n.constant=e.value;n.signature={e.unit};}
        else if(e.action==JFMNodeAction::Remove) {
            if(d.output==n.id||std::any_of(d.nodes.begin(),d.nodes.end(),[&](const auto& q){return std::find(q.operands.begin(),q.operands.end(),n.id)!=q.operands.end();}))
                fail(ErrorCode::InvalidModel,n.id,"Disconnect this node and choose another output before removing it");
            std::erase_if(d.nodes,[&](const auto& q){return q.id==e.node;});std::erase_if(draft.layout,[&](const auto& q){return q.node==e.node;});
        }
    }
    signatures(d);
}
}
