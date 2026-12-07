#pragma once
#include <nlohmann/json.hpp>

namespace SST::PythonSource {
inline std::string String(std::string_view value) {
    std::string result="'";
    constexpr char hex[]="0123456789abcdef";
    for(unsigned char c:value) {
        if(c=='\\' || c=='\''){result+='\\';result+=static_cast<char>(c);}
        else if(c<32 || c==127){result+="\\x";result+=hex[c>>4];result+=hex[c&15];}
        else result+=static_cast<char>(c);
    }
    return result+"'";
}
// Output edge shared by History as Python exporters; never a C++ transport codec.
inline std::string Literal(const nlohmann::json& value) {
    if(value.is_null())return "None";
    if(value.is_boolean())return value.get<bool>()?"True":"False";
    if(value.is_string())return String(value.get_ref<const std::string&>());
    if(value.is_primitive())return value.dump();
    std::string result=value.is_array()?"[":"{";bool first=true;
    for(auto it=value.begin();it!=value.end();++it) {
        if(!first)result+=", ";first=false;
        if(value.is_object())result+=Literal(it.key())+": ";
        result+=Literal(it.value());
    }
    return result+(value.is_array()?"]":"}");
}
}
