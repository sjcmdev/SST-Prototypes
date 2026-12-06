#include "Analysis/JFMModelFormula.hpp"
#include <sst/physics/jfm_model.hpp>
#include <sst/physics/coupled_diode.hpp>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <bit>

namespace SST::Prototypes::JFM {
using namespace sst::math::model;
namespace {
constexpr const char* blocks[] = {"jfm_2p", "jfm_rs", "jfm_rsh", "jfm_4p", "jfm_photo",
    "jfm_rs_photo", "jfm_rsh_photo", "jfm_5p", "jfm_6p", "jfm_7p", "coupled"};
const Primitive& primitive(std::size_t i) {
    return i == 10 ? sst::physics::coupledDiodeCatalog()[0] : sst::physics::jfmPrimitiveCatalog()[i];
}
std::string number(double v) {
    char b[64];auto r=std::to_chars(b,b+sizeof(b),v,std::chars_format::general,17);
    if(r.ec!=std::errc{})throw ModelError(ErrorCode::InvalidModel,{},"Cannot format constant");
    return {b,r.ptr};
}
bool identifier(std::string_view s) {
    if(s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0]=='_'))return false;
    return std::all_of(s.begin(),s.end(),[](unsigned char c){return std::isalnum(c)||c=='_';});
}
class Parser {
    std::string_view text;
    std::size_t pos=0, depth=0;
    ModelDefinition d;
    std::map<std::string,NodeId,std::less<>> names;
    [[noreturn]] void fail(const char* message, ErrorCode code=ErrorCode::InvalidModel) const {
        throw JFMFormulaError(code,{std::uint32_t(pos),std::uint32_t(std::min(pos+1,text.size()))},message);
    }
    void space(){while(pos<text.size()&&std::isspace(static_cast<unsigned char>(text[pos])))++pos;}
    bool take(char c){space();if(pos<text.size()&&text[pos]==c){++pos;return true;}return false;}
    void need(char c){if(!take(c))fail("Expected delimiter");}
    std::string name() {
        space();const auto begin=pos;
        while(pos<text.size()&&(std::isalnum(static_cast<unsigned char>(text[pos]))||text[pos]=='_'))++pos;
        auto s=text.substr(begin,pos-begin);
        if(!identifier(s))fail("Expected identifier");
        return std::string(s);
    }
    NodeId add(Node n,std::size_t begin) {
        if(d.nodes.size()>=Limits::nodes)fail("Formula node limit",ErrorCode::Limit);
        n.id=NodeId(d.nodes.size());n.source={std::uint32_t(begin),std::uint32_t(pos)};
        d.nodes.push_back(std::move(n));return d.nodes.back().id;
    }
    Unit unit(NodeId id) const {return d.nodes[std::uint32_t(id)].signature.unit;}
    NodeId operation(Op op,std::vector<NodeId> args,std::size_t begin) {
        Node n;n.op=op;n.operands=std::move(args);
        if(op==Op::Add||op==Op::Subtract||op==Op::Negate||op==Op::Sqrt)n.signature.unit=unit(n.operands[0]);
        if(op==Op::Sqrt)for(auto& v:n.signature.unit.powers)v/=2;
        if(op==Op::Multiply||op==Op::Divide) {
            auto a=unit(n.operands[0]),b=unit(n.operands[1]);
            if(a.jfmNonlinearScale||b.jfmNonlinearScale)fail("Legacy scale requires a diode block",ErrorCode::Dimension);
            for(std::size_t i=0;i<7;++i) {
                const int v=a.powers[i]+(op==Op::Multiply?b.powers[i]:-b.powers[i]);
                if(v < -32 || v > 32)fail("Unit exponent limit",ErrorCode::Dimension);
                n.signature.unit.powers[i]=v;
            }
        }
        return add(std::move(n),begin);
    }
    NodeId atom() {
        space();const auto begin=pos;
        if(++depth>Limits::depth)fail("Formula depth limit",ErrorCode::Limit);
        struct Pop {std::size_t& depth;~Pop(){--depth;}} pop{depth};
        if(take('(')){auto id=expression();need(')');return id;}
        if(pos<text.size()&&(std::isdigit(static_cast<unsigned char>(text[pos]))||text[pos]=='.')) {
            Node n;const auto r=std::from_chars(text.data()+pos,text.data()+text.size(),n.constant);
            if(r.ec!=std::errc{}||!std::isfinite(n.constant))fail("Expected finite number");
            pos=r.ptr-text.data();
            if(take('[')) {
                const auto start=pos;while(pos<text.size()&&text[pos]!=']')++pos;
                if(pos==text.size())fail("Unclosed unit");
                try {n.signature.unit=JFMParseUnit(text.substr(start,pos-start));}
                catch(const ModelError&){fail("Unknown SI unit",ErrorCode::Dimension);}
                ++pos;
            }
            return add(std::move(n),begin);
        }
        const auto key=name();
        if(!take('(')) {
            auto it=names.find(key);if(it==names.end())fail("Unknown input, parameter or let name");
            // Each occurrence retains its own span; lowering performs CSE.
            auto n=d.nodes[std::uint32_t(it->second)];return add(std::move(n),begin);
        }
        std::vector<NodeId> args;
        if(!take(')'))do {
            if(args.size()>=Limits::arity)fail("Function argument limit",ErrorCode::Arity);
            args.push_back(expression());
            if(take(')'))break;
            need(',');
        }while(true);
        constexpr const char* funcs[]={"exp","expm1","log","log1p","sqrt","pow"};
        constexpr Op ops[]={Op::Exp,Op::Expm1,Op::Log,Op::Log1p,Op::Sqrt,Op::Pow};
        for(std::size_t i=0;i<6;++i)if(key==funcs[i]) {
            if(args.size()!=(i==5?2:1))fail("Scalar function arity",ErrorCode::Arity);
            return operation(ops[i],std::move(args),begin);
        }
        for(std::size_t i=0;i<11;++i)if(key==blocks[i]) {
            const auto& p=primitive(i);Node n;n.op=Op::Primitive;n.primitive=p.id;n.primitiveVersion=p.version;
            n.signature=p.output;n.operands=std::move(args);return add(std::move(n),begin);
        }
        fail("Unknown function");
    }
    NodeId unary() {
        if(++depth>Limits::depth)fail("Formula depth limit",ErrorCode::Limit);
        struct Pop {std::size_t& depth;~Pop(){--depth;}} pop{depth};
        space();const auto begin=pos;
        if(take('-')) {
            space();const bool numeric=pos<text.size()&&(std::isdigit(static_cast<unsigned char>(text[pos]))||text[pos]=='.');
            auto arg=unary();auto& n=d.nodes[std::uint32_t(arg)];
            if(numeric&&n.op==Op::Constant){n.constant=-n.constant;n.source.begin=std::uint32_t(begin);return arg;}
            return operation(Op::Negate,{arg},begin);
        }
        if(take('+'))return unary();return power();
    }
    NodeId power(){
        if(++depth>Limits::depth)fail("Formula depth limit",ErrorCode::Limit);
        struct Pop {std::size_t& depth;~Pop(){--depth;}} pop{depth};
        space();auto begin=pos;auto lhs=atom();if(take('^'))lhs=operation(Op::Pow,{lhs,unary()},begin);return lhs;
    }
    NodeId term() {
        space();auto begin=pos;auto lhs=unary();
        for(;;)if(take('*'))lhs=operation(Op::Multiply,{lhs,unary()},begin);
        else if(take('/'))lhs=operation(Op::Divide,{lhs,unary()},begin);else return lhs;
    }
    NodeId expression() {
        space();auto begin=pos;auto lhs=term();
        for(;;)if(take('+'))lhs=operation(Op::Add,{lhs,term()},begin);
        else if(take('-'))lhs=operation(Op::Subtract,{lhs,term()},begin);else return lhs;
    }
public:
    Parser(std::string_view t,std::span<const Parameter> parameters):text(t) {
        if(text.size()>JFMFormulaLimit || parameters.size()>Limits::parameters)fail("Formula size limit",ErrorCode::Limit);
        d.inputs={{volt},{kelvin}};d.outputSignature={amp};d.parameters.assign(parameters.begin(),parameters.end());
        for(int i=0;i<2;++i){Node n;n.op=Op::Input;n.input=i;n.signature=d.inputs[i];names[i?"T":"V"]=add(n,0);}
        for(const auto& p:parameters) {
            if(!identifier(p.name)||p.name=="let"||names.contains(p.name))fail("Invalid or duplicate parameter name");
            Node n;n.op=Op::Parameter;n.parameter=p.id;n.signature=p.signature;names[p.name]=add(n,0);
        }
    }
    ModelDefinition parse() {
        space();
        while(text.substr(pos,3)=="let" && pos+3<text.size() && std::isspace(static_cast<unsigned char>(text[pos+3]))) {
            pos+=3;auto key=name();if(names.contains(key)||key=="let")fail("Duplicate let name");
            need('=');auto value=expression();need(';');names[key]=value;space();
        }
        d.output=expression();space();if(pos!=text.size())fail("Unexpected token");return std::move(d);
    }
};
}
std::string JFMUnitLabel(Unit u) {
    if(u==dimensionless)return "1";if(u==volt)return "V";if(u==amp)return "A";
    if(u==ohm)return "ohm";if(u==kelvin)return "K";if(u==jfmScale)return "V^alpha/A";
    std::string result="si:";for(int e:u.powers){result+=std::to_string(e);result+=',';}result.pop_back();return result;
}
Unit JFMParseUnit(std::string_view s) {
    for(auto u:{dimensionless,volt,amp,ohm,kelvin,jfmScale})if(s==JFMUnitLabel(u))return u;
    Unit u;
    if(s.starts_with("si:")) {
        s.remove_prefix(3);
        for(int i=0;i<7;++i) {
            auto r=std::from_chars(s.data(),s.data()+s.size(),u.powers[i]);
            if(r.ec!=std::errc{}||u.powers[i]<-32||u.powers[i]>32)break;
            s.remove_prefix(r.ptr-s.data());
            if(i==6&&s.empty())return u;
            if(s.empty()||s.front()!=',')break;s.remove_prefix(1);
        }
    }
    throw ModelError(ErrorCode::Dimension,{},"Unknown SI unit");
}
ModelDefinition ParseJFMFormula(std::string_view text,std::span<const Parameter> parameters) {return Parser(text,parameters).parse();}
std::string PrintJFMFormula(const ModelDefinition& d,std::vector<SourceSpan>* nodeSpans) {
    std::set<std::string> symbols={"V","T","let"};
    for(const auto& p:d.parameters)if(!identifier(p.name)||!symbols.insert(p.name).second)
        throw ModelError(ErrorCode::InvalidModel,{},"Parameter name is not a unique formula symbol");
    if(nodeSpans)nodeSpans->assign(d.nodes.size(),{});
    std::map<NodeId,const Node*> nodes;for(const auto& n:d.nodes)nodes[n.id]=&n;
    std::map<NodeId,std::string> names;std::set<NodeId> active;std::string out,prefix="_n";
    while(std::any_of(d.parameters.begin(),d.parameters.end(),[&](const auto& p){return p.name.starts_with(prefix);}))prefix+='_';
    std::function<std::string(NodeId)> visit=[&](NodeId id)->std::string {
        if(names.contains(id))return names.at(id);
        if(!nodes.contains(id)||active.size()>=Limits::depth||!active.insert(id).second)
            throw ModelError(ErrorCode::InvalidModel,id,"Cannot print invalid graph");
        const auto& n=*nodes.at(id);std::vector<std::string> a;
        std::size_t arity=0;
        if(n.op==Op::Negate||(n.op>=Op::Exp&&n.op<=Op::Sqrt))arity=1;
        if((n.op>=Op::Add&&n.op<=Op::Divide)||n.op==Op::Pow)arity=2;
        if(n.op==Op::Primitive) {
            bool found=false;for(std::size_t i=0;i<11;++i)if(primitive(i).id==n.primitive&&primitive(i).version==n.primitiveVersion){arity=primitive(i).inputs.size();found=true;}
            if(!found)throw ModelError(ErrorCode::UnknownPrimitive,id,"Unknown formula primitive/version");
        }
        if(n.operands.size()!=arity)throw ModelError(ErrorCode::Arity,id,"Cannot print invalid graph arity");
        for(auto arg:n.operands)a.push_back(visit(arg));
        std::string value;
        if(n.op==Op::Input)value=n.input==0?"V":"T";
        else if(n.op==Op::Parameter) {
            auto p=std::find_if(d.parameters.begin(),d.parameters.end(),[&](const auto& p){return p.id==n.parameter;});
            if(p==d.parameters.end())throw ModelError(ErrorCode::InvalidModel,id,"Unknown parameter");value=p->name;
        } else if(n.op==Op::Constant)value=number(n.constant)+(n.signature.unit==dimensionless?"":"["+JFMUnitLabel(n.signature.unit)+"]");
        else if(n.op==Op::Negate)value="-("+a.at(0)+")";
        else if(n.op>=Op::Add&&n.op<=Op::Divide) {
            constexpr const char* ops[]={" + "," - "," * "," / "};value="("+a.at(0)+ops[int(n.op)-int(Op::Add)]+a.at(1)+")";
        } else {
            std::string f;
            if(n.op==Op::Primitive){for(std::size_t i=0;i<11;++i)if(primitive(i).id==n.primitive&&primitive(i).version==n.primitiveVersion)f=blocks[i];}
            else {constexpr const char* funcs[]={"exp","expm1","log","log1p","sqrt","pow"};if(n.op>=Op::Exp&&n.op<=Op::Pow)f=funcs[int(n.op)-int(Op::Exp)];}
            if(f.empty())throw ModelError(ErrorCode::UnknownPrimitive,id,"Unknown formula operation/version");
            value=f+"(";for(std::size_t i=0;i<a.size();++i){if(i)value+=", ";value+=a[i];}value+=")";
        }
        if(n.op!=Op::Input&&n.op!=Op::Parameter) {
            auto key=prefix+std::to_string(std::uint32_t(id));const auto begin=out.size()+4+key.size()+3;
            if(nodeSpans)(*nodeSpans)[nodes.at(id)-d.nodes.data()]={std::uint32_t(begin),std::uint32_t(begin+value.size())};
            out+="let "+key+" = "+value+";\n";value=key;
        }
        if(out.size()>JFMFormulaLimit)throw ModelError(ErrorCode::Limit,id,"Printed formula size limit");
        active.erase(id);names[id]=value;return value;
    };
    auto output=visit(d.output);out+=output;
    if(out.size()>JFMFormulaLimit)throw ModelError(ErrorCode::Limit,d.output,"Printed formula size limit");return out;
}
JFMModelDraft DefaultJFMModelDraft() {
    JFMModelDraft d;d.ir=sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin::SDRsRshIph);
    d.parameters=d.ir.parameters;d.text="jfm_5p(V, T, I0, A, Rs, Rsh, Iph)";return d;
}
std::uint64_t JFMModelSemanticHash(const CompiledModel& model) {
    // Typed canonical-byte identity, never data transport or a security digest.
    std::uint64_t hash=14695981039346656037ull;
    auto word=[&](std::uint64_t v){for(int i=0;i<8;++i){hash^=(v>>(8*i))&255;hash*=1099511628211ull;}};
    auto signature=[&](Signature s){word(unsigned(s.type));for(int e:s.unit.powers)word(std::uint64_t(e));word(s.unit.jfmNonlinearScale);};
    word(1);word(model.inputs().size());for(auto s:model.inputs())signature(s);signature(model.outputSignature());
    word(model.parameters().size());for(const auto& p:model.parameters()) {
        word(std::uint32_t(p.id));signature(p.signature);word(std::bit_cast<std::uint64_t>(p.value));
        word(std::bit_cast<std::uint64_t>(p.lower));word(std::bit_cast<std::uint64_t>(p.upper));word(p.free);
    }
    word(model.instructions().size());for(const auto& n:model.instructions()) {
        word(unsigned(n.op));signature(n.signature);word(n.binding);word(std::uint32_t(n.primitive));word(n.primitiveVersion);
        word(std::bit_cast<std::uint64_t>(n.constant));word(n.operands.size());for(auto id:n.operands)word(id);
    }
    return hash;
}
}
