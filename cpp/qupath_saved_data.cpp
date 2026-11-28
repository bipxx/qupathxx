#include "qupathxx/object_properties.hpp"
#include "qupath_saved_data.hpp"
#include "qupath_polygon.hpp"
#include "class_registry.hpp"
#include "qupathxx/image_data_properties.hpp"
#include "tma_internal.hpp"
#include <stdexcept>
#if defined(QUPATHXX_HAS_PROJECT) && defined(QUPATHXX_HAS_INTERCHANGE)
#include "qupath_axis_calibration.hpp"
#include "strict_json.hpp"
#include "utf8_text.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <sstream>
#include <locale>
#ifdef QUPATHXX_HAS_GEOS
#include <geos_c.h>
#endif

// Data-only reader for the pinned QuPath ObjectOutputStream representation.
// Oracle serialization protocol chapter 6 defines the framing/handles. No Java
// classes, constructors, readObject/readResolve methods or scripts are executed.
namespace qpx::detail {
namespace {
using Json=nlohmann::json;
using Id=std::size_t;
[[noreturn]] void invalid(const std::string& message) {throw std::invalid_argument("QuPath saved data: "+message);}
struct Node {
    enum Kind {Null,Text,Primitive,Descriptor,Object,Array,Block,Enum,Class} kind=Null;
    std::string text,bytes;
    char type=0;std::uint64_t bits=0;
    Id descriptor=0,parent=0;unsigned flags=0;
    std::vector<std::pair<char,std::string>> schema;
    std::map<std::string,Id> fields;
    std::vector<Id> values;
    std::map<std::string,std::vector<Id>> extras;
};
class Stream {
    std::string_view input;std::size_t offset=0,allocated=0;unsigned depth=0;
    std::vector<Id> handles;const std::atomic<bool>* cancelled;
    void charge(std::size_t n) {if(n>256ull*1024*1024-allocated)invalid("decoded storage exceeds 256 MiB");allocated+=n;}
    void poll() const {if(cancelled && cancelled->load())throw std::runtime_error("QuPath import cancelled");}
    Id add(Node value,bool handle=false) {
        if(nodes.size()>=1000000)invalid("too many serialized values");
        charge(sizeof(Node)+value.text.size()+value.bytes.size());nodes.push_back(std::move(value));
        const auto id=nodes.size()-1;if(handle)handles.push_back(id);return id;
    }
    std::string take(std::size_t n) {
        poll();if(n>input.size()-offset)invalid("truncated stream");
        std::string out(input.substr(offset,n));offset+=n;return out;
    }
    std::string utf(std::size_t n) {
        const auto bytes=take(n);std::vector<std::uint16_t> units;units.reserve(n);
        for(std::size_t i=0;i<n;) {
            unsigned a=static_cast<unsigned char>(bytes[i++]),u=0;
            if(a>0 && a<128)u=a;
            else if((a&0xe0)==0xc0) {
                if(i>=n)invalid("truncated modified UTF-8");const unsigned b=static_cast<unsigned char>(bytes[i++]);
                if((b&0xc0)!=0x80)invalid("invalid modified UTF-8");u=((a&31)<<6)|(b&63);
                if(u<128 && !(a==0xc0 && b==0x80))invalid("overlong modified UTF-8");
            } else if((a&0xf0)==0xe0) {
                if(n-i<2)invalid("truncated modified UTF-8");const unsigned b=static_cast<unsigned char>(bytes[i++]),c=static_cast<unsigned char>(bytes[i++]);
                if((b&0xc0)!=0x80 || (c&0xc0)!=0x80)invalid("invalid modified UTF-8");u=((a&15)<<12)|((b&63)<<6)|(c&63);if(u<2048)invalid("overlong modified UTF-8");
            } else invalid("invalid modified UTF-8 byte");
            units.push_back(std::uint16_t(u));
        }
        std::string out;
        for(std::size_t i=0;i<units.size();++i) {
            unsigned u=units[i];
            if(u>=0xd800 && u<=0xdbff) {if(i+1==units.size() || units[i+1]<0xdc00 || units[i+1]>0xdfff)invalid("unpaired UTF-16 surrogate");u=0x10000+((u-0xd800)<<10)+(units[++i]-0xdc00);}
            else if(u>=0xdc00 && u<=0xdfff)invalid("unpaired UTF-16 surrogate");
            if(u<128)out+=char(u);
            else if(u<2048) {out+=char(0xc0|(u>>6));out+=char(0x80|(u&63));}
            else if(u<65536) {out+=char(0xe0|(u>>12));out+=char(0x80|((u>>6)&63));out+=char(0x80|(u&63));}
            else {out+=char(0xf0|(u>>18));out+=char(0x80|((u>>12)&63));out+=char(0x80|((u>>6)&63));out+=char(0x80|(u&63));}
        }
        return out;
    }
    std::string short_utf() {return utf(std::size_t(integer(2)));}
    static unsigned width(char type) {
        switch(type) {case 'B':case 'Z':return 1;case 'C':case 'S':return 2;case 'F':case 'I':return 4;case 'D':case 'J':return 8;default:invalid("unknown primitive field type");}
    }
    Id primitive(char type) {Node n;n.kind=Node::Primitive;n.type=type;n.bits=integer(width(type));return add(std::move(n));}
    std::vector<Id> annotation() {
        std::vector<Id> out;
        while(true) {if(offset==input.size())invalid("unterminated object data");if(static_cast<unsigned char>(input[offset])==0x78) {++offset;return out;}charge(sizeof(Id));out.push_back(value());}
    }
    Id class_descriptor() {auto id=value();if(id && nodes[id].kind!=Node::Descriptor)invalid("class descriptor expected");return id;}
    void fields(Id object,Id descriptor) {
        if(!descriptor) return;
        const auto parent=nodes[descriptor].parent;fields(object,parent);
        const auto schema=nodes[descriptor].schema;
        for(const auto& [type,name]:schema) {
            Id id=(type=='L' || type=='[')?value():primitive(type);
            if(!nodes[object].fields.emplace(name,id).second)invalid("shadowed serialized field");charge(name.size()+64);
        }
        if(nodes[descriptor].flags&1) {auto extra=annotation();nodes[object].extras.emplace(nodes[descriptor].text,std::move(extra));}
    }
public:
    std::vector<Node> nodes{Node{}};
    Stream(const std::string& bytes,const std::atomic<bool>* flag):input(bytes),cancelled(flag) {
        if(bytes.size()>256ull*1024*1024)invalid("input exceeds 256 MiB");
        if(integer(2)!=0xaced || integer(2)!=5)invalid("unsupported stream header");
    }
    std::uint64_t integer(unsigned n) {poll();if(n>input.size()-offset)invalid("truncated stream");std::uint64_t v=0;while(n--)v=(v<<8)|static_cast<unsigned char>(input[offset++]);return v;}
    bool done() const {return offset==input.size();}
    Id value() {
        if(depth>=128)invalid("serialization nesting exceeds 128 levels");
        ++depth;struct Pop {unsigned& value;~Pop(){--value;}} pop{depth};
        const auto token=integer(1);
        if(token==0x70)return 0;
        if(token==0x71) {auto h=integer(4);if(h<0x7e0000 || h-0x7e0000>=handles.size())invalid("invalid reference handle");return handles[std::size_t(h-0x7e0000)];}
        if(token==0x74 || token==0x7c) {auto count=integer(token==0x74?2:8);if(count>16*1024*1024)invalid("serialized string exceeds 16 MiB");Node n;n.kind=Node::Text;n.text=utf(std::size_t(count));return add(std::move(n),true);}
        if(token==0x77 || token==0x7a) {auto count=integer(token==0x77?1:4);Node n;n.kind=Node::Block;n.bytes=take(std::size_t(count));return add(std::move(n));}
        if(token==0x72) {
            Node n;n.kind=Node::Descriptor;n.text=short_utf();n.bits=integer(8);
            if(n.text.rfind("qupath.",0)==0 && n.bits!=1 && n.bits!=0)invalid("unsupported QuPath class version");
            const auto id=add(std::move(n),true);nodes[id].flags=unsigned(integer(1));const auto flags=nodes[id].flags;
            if(flags!=0 && flags!=2 && flags!=3 && flags!=12 && flags!=18)invalid("unsupported class serialization flags");
            auto count=integer(2);if(count>256)invalid("too many class fields");
            // A Class value may describe a non-serializable class with no serialized data.
            if(flags==0 && (count || nodes[id].bits))invalid("invalid non-serializable class descriptor");
            std::set<std::string> seen;
            while(count--) {
                const auto type=char(integer(1));const auto name=short_utf();
                if(!seen.insert(name).second)invalid("duplicate class field");
                if(type=='L' || type=='[') {const auto ref=value();if(!ref || nodes[ref].kind!=Node::Text)invalid("invalid field descriptor");}
                else width(type);
                charge(name.size()+64);nodes[id].schema.emplace_back(type,name);
            }
            if(!annotation().empty())invalid("annotated class descriptors unsupported");
            const auto parent=class_descriptor();
            if(parent && (flags==0 || nodes[parent].flags==0))invalid("invalid non-serializable superclass descriptor");
            unsigned ancestors=0;for(auto p=parent;p;p=nodes[p].parent)if(p==id || ++ancestors>128)invalid("cyclic or excessive superclass descriptors");
            nodes[id].parent=parent;return id;
        }
        if(token==0x76) {
            const auto desc=class_descriptor();
            if(!desc)invalid("missing class descriptor for class value");
            Node n;
            n.kind=Node::Class;
            n.descriptor=desc;
            n.text=nodes[desc].text;
            return add(std::move(n),true);
        }
        if(token==0x73 || token==0x75 || token==0x7e) {
            const auto desc=class_descriptor();if(!desc)invalid("missing object class");
            if(nodes[desc].flags==0)invalid("non-serializable object class");
            Node n;n.kind=token==0x75?Node::Array:(token==0x7e?Node::Enum:Node::Object);n.descriptor=desc;
            const auto id=add(std::move(n),true);const auto name=nodes[desc].text;
            if(token==0x7e) {if(nodes[desc].flags!=18)invalid("invalid enum class");const auto text=value();if(!text || nodes[text].kind!=Node::Text)invalid("invalid enum name");nodes[id].text=nodes[text].text;return id;}
            if(token==0x75) {
                if(name.size()<2 || name[0]!='[')invalid("invalid array descriptor");
                const auto count=integer(4);if(count>8000000)invalid("array exceeds element limit");
                if(name[1]=='L' || name[1]=='[') {
                    charge(std::size_t(count)*sizeof(Id));nodes[id].values.reserve(std::size_t(count));
                    for(std::size_t i=0;i<count;++i) {const auto item=value();nodes[id].values.push_back(item);}
                } else {const auto bytes=std::size_t(count)*width(name[1]);charge(bytes);nodes[id].bytes=take(bytes);}
            } else if(nodes[desc].flags==12) {auto extra=annotation();nodes[id].extras.emplace(name,std::move(extra));}
            else {if(nodes[desc].flags&16)invalid("enum encoded as object");fields(id,desc);}
            return id;
        }
        invalid("unsupported serialization token "+std::to_string(token));
    }
    const Node& at(Id id) const {if(id>=nodes.size())invalid("invalid value reference");return nodes[id];}
    std::string name(Id id) const {return id && at(id).descriptor?at(at(id).descriptor).text:std::string{};}
};
// Externalizable and writeObject primitive bytes may span multiple block records.
class Data {
    const Stream& stream;const std::vector<Id>& values;std::size_t pos=0,byte=0;
public:
    Data(const Stream& s,const std::vector<Id>& v):stream(s),values(v) {}
    Id object() {if(byte || pos==values.size() || stream.at(values[pos]).kind==Node::Block)invalid("object expected in external data");return values[pos++];}
    std::uint64_t integer(unsigned n) {
        std::uint64_t result=0;
        while(n--) {
            if(pos==values.size() || stream.at(values[pos]).kind!=Node::Block)invalid("primitive block expected");
            const auto& bytes=stream.at(values[pos]).bytes;
            if(byte==bytes.size()) {++pos;byte=0;++n;continue;}
            result=(result<<8)|static_cast<unsigned char>(bytes[byte++]);if(byte==bytes.size()) {++pos;byte=0;}
        }
        return result;
    }
    bool done() const {return pos==values.size() && byte==0;}
    void finish() const {if(!done())invalid("unexpected trailing external data");}
};
double floating(std::uint64_t bits,bool single=false) {
    if(single) {auto v=std::uint32_t(bits);float f;std::memcpy(&f,&v,4);return f;}
    double d;std::memcpy(&d,&bits,8);return d;
}

class Decoder {
    struct UnsupportedProperty : std::runtime_error {using std::runtime_error::runtime_error;};
    const Stream& stream;QuPathSavedData result;std::set<Id> objects;std::size_t count=0;
    const std::atomic<bool>* cancelled;
    std::map<Id,std::string> class_ids;
    std::map<std::string,ObjectClass> class_definitions;
    std::shared_ptr<const TmaGridInfo> tma_grid;
    std::map<Id,std::pair<std::size_t,std::size_t>> tma_slots;
    const Node& at(Id id) const {return stream.at(id);}
    void poll() const {if(cancelled && cancelled->load())throw std::runtime_error("QuPath import cancelled");}
    Id field(Id id,const std::string& key) const {const auto& fields=at(id).fields;const auto it=fields.find(key);if(it==fields.end())invalid("missing field "+key+" in "+stream.name(id));return it->second;}
    const std::vector<Id>& extra(Id id) const {
        const auto& n=at(id);auto found=n.extras.find(stream.name(id));if(found==n.extras.end())invalid("missing external data for "+stream.name(id));return found->second;
    }
    std::string text(Id id,bool nullable=false) const {
        if(!id && nullable)return {};
        if(at(id).kind!=Node::Text)invalid("string expected");bounded_utf8(at(id).text,4096);return at(id).text;
    }
    std::uint64_t number(Id id,char type) const {if(at(id).kind!=Node::Primitive || at(id).type!=type)invalid("primitive type mismatch");return at(id).bits;}
    std::int32_t int_field(Id id,const std::string& key) const {return std::int32_t(number(field(id,key),'I'));}
    double double_field(Id id,const std::string& key) const {const auto v=floating(number(field(id,key),'D'));if(!std::isfinite(v))invalid("non-finite coordinate");return v;}
    void issue(const std::string& code,const std::string& message) {for(auto& i:result.issues)if(i.code==code && i.message==message) {++i.count;return;}result.issues.push_back({code,message,1});}
    std::map<std::string,std::string> metadata(Id id) const {
        if(stream.name(id)!="qupath.lib.objects.MetadataMap")invalid("unsupported object metadata representation");
        Data d(stream,extra(id));const auto version=d.object();
        if(stream.name(version)!="java.lang.Integer" || number(field(version,"value"),'I')!=1)invalid("unsupported metadata version");
        const auto keys=d.object(),values=d.object();d.finish();
        if(at(keys).kind!=Node::Array || at(values).kind!=Node::Array || at(keys).values.size()!=at(values).values.size())invalid("invalid metadata arrays");
        std::map<std::string,std::string> out;
        for(std::size_t i=0;i<at(keys).values.size();++i)if(!out.emplace(text(at(keys).values[i]),text(at(values).values[i])).second)invalid("duplicate metadata key");
        return out;
    }
    static bool list_wrapper(std::string_view name) {
        return name=="java.util.Collections$UnmodifiableList" || name=="java.util.Collections$UnmodifiableRandomAccessList" ||
               name=="java.util.Collections$SynchronizedList" || name=="java.util.Collections$SynchronizedRandomAccessList";
    }
    static bool map_wrapper(std::string_view name) {
        return name=="java.util.Collections$UnmodifiableMap" || name=="java.util.Collections$SynchronizedMap";
    }
    Id unwrap_collection(Id id,bool (*is_wrapper)(std::string_view),const char* member) const {
        std::set<Id> seen;
        while(at(id).kind==Node::Object && is_wrapper(stream.name(id))) {
            if(!seen.insert(id).second)throw UnsupportedProperty("cyclic collection wrapper");
            if(seen.size()>128)throw UnsupportedProperty("collection wrapper nesting exceeds 128 levels");
            id=field(id,member);
        }
        return id;
    }
    std::vector<Id> list(Id id,std::size_t limit=4096,bool property_list=false) const {
        id=unwrap_collection(id,list_wrapper,"list");
        const auto name=stream.name(id);
        if(at(id).kind==Node::Object) {
            if(name=="java.util.Collections$EmptyList")return {};
            if(name=="java.util.Collections$SingletonList") {
                if(limit==0)invalid("saved list exceeds item limit");
                return {field(id,"element")};
            }
            const bool array_list=name=="java.util.ArrayList";
            if(array_list || name=="java.util.LinkedList" || name=="java.util.CollSer") {
                if(name=="java.util.CollSer") {
                    const auto tag=int_field(id,"tag");
                    if(tag!=1 && !(property_list && tag==4))invalid("unsupported saved list collection tag");
                }
                Data data(stream,extra(id));
                const auto n=data.integer(4);
                if(n>limit)invalid("saved list exceeds item limit");
                if(array_list && int_field(id,"size")!=std::int32_t(n))invalid("invalid saved list size");
                std::vector<Id> out;
                out.reserve(std::size_t(n));
                for(std::size_t i=0;i<n;++i)out.push_back(data.object());
                data.finish();
                return out;
            }
            if(name=="java.util.Arrays$ArrayList") {
                const auto array=field(id,"a");
                if(at(array).kind!=Node::Array || at(array).values.size()>limit)invalid("invalid saved list array");
                return at(array).values;
            }
        }
        if(property_list)throw UnsupportedProperty("unsupported list class "+name);
        invalid("unsupported measurement list representation: "+name);
    }
    Json measurement_json(double v) const {
        if(std::isnan(v))return "NaN";if(std::isinf(v))return v>0?"Infinity":"-Infinity";return v;
    }
    Json measurements(Id id) const {
        Json out=Json::object();if(!id)return out;const auto name=stream.name(id);
        auto put=[&](const std::string& key,double value) {if(out.contains(key))invalid("duplicate saved measurement");out[key]=measurement_json(value);};
        if(name=="qupath.lib.measurements.DefaultMeasurementList") {
            for(auto measurement:list(field(id,"list"))) {
                const auto type=stream.name(measurement);const bool single=type=="qupath.lib.measurements.FloatMeasurement";
                if(!single && type!="qupath.lib.measurements.DoubleMeasurement")invalid("unsupported saved measurement type: "+type);
                put(text(field(measurement,"name")),floating(number(field(measurement,"value"),single?'F':'D'),single));
            }
        } else if(name=="qupath.lib.measurements.NumericMeasurementList$DoubleList" || name=="qupath.lib.measurements.NumericMeasurementList$FloatList") {
            const bool single=name.find("FloatList")!=std::string::npos;const auto names=list(field(id,"names"));const auto values=field(id,"values");
            if(stream.name(values)!=(single?"[F":"[D"))invalid("invalid numeric measurement values");const auto& bytes=at(values).bytes;const unsigned width=single?4:8;
            if(bytes.size()/width<names.size())invalid("short numeric measurement array");
            for(std::size_t i=0;i<names.size();++i) {std::uint64_t n=0;for(unsigned j=0;j<width;++j)n=(n<<8)|static_cast<unsigned char>(bytes[i*width+j]);put(text(names[i]),floating(n,single));}
        } else invalid("unsupported measurement storage: "+name);
        return out;
    }
    std::string class_key(Id id,unsigned depth=0) {
        if(!id)return {};
        if(depth>=32 || stream.name(id)!="qupath.lib.objects.classes.PathClass")invalid("unsupported/cyclic classification");
        const auto cached=class_ids.find(id);if(cached!=class_ids.end())return cached->second;
        const auto name=text(field(id,"name"),true);const auto parent=class_key(field(id,"parentClass"),depth+1);
        if(name.empty()) {if(!parent.empty())invalid("null derived class name");return {};}
        if(name.find(':')!=std::string::npos || name.find('\n')!=std::string::npos)invalid("invalid saved class leaf");
        const auto key=parent.empty()?name:parent+": "+name;std::optional<std::uint32_t> raw;
        if(const auto color=field(id,"colorRGB")) {
            if(stream.name(color)!="java.lang.Integer")invalid("invalid class color");raw=static_cast<std::uint32_t>(number(field(color,"value"),'I'));
        }
        auto value=ObjectClass::definition(key,raw,parent);
        value=resolve_class_definition(value,[&](const std::string& key)->const ObjectClass* {const auto found=class_definitions.find(key);return found==class_definitions.end()?nullptr:&found->second;});
        const auto found=class_definitions.find(key);
        if(found!=class_definitions.end() && !(found->second==value))invalid("conflicting saved class definitions");
        if(found==class_definitions.end()) {if(class_definitions.size()>=65536)invalid("too many saved classes");class_definitions.emplace(key,value);}
        class_ids.emplace(id,key);return key;
    }
    Json classification(Id id) {
        const auto key=class_key(id);if(key.empty())return nullptr;
        const auto& value=class_definitions.at(key);const auto c=value.color;
        Json out={{"color",Json::array({(c>>16)&255,(c>>8)&255,c&255})}};
        if(value.parent.empty())out["name"]=key;else out["names"]=class_path(class_definitions,key);
        if(value.color_present && value.alpha!=0 && value.alpha!=255)out["color"].push_back(value.alpha);
        return out;
    }
    Ring coordinates(Id xs,Id ys,std::size_t limit) const {
        const auto& x=at(xs).bytes;
        const auto& y=at(ys).bytes;
        if(at(xs).kind!=Node::Array || at(ys).kind!=Node::Array || stream.name(xs)!="[F" || stream.name(ys)!="[F" ||
           x.size()!=y.size() || x.size()%4)
            invalid("invalid coordinate arrays");
        if(x.size()/4>limit)invalid("saved ROI exceeds vertex limit");
        Ring points;
        points.reserve(x.size()/4);
        for(std::size_t i=0;i<x.size();i+=4) {
            if(i%512==0)poll();
            const auto read=[i](const std::string& bytes) {
                std::uint32_t bits=0;
                for(unsigned k=0;k<4;++k)bits=(bits<<8)|static_cast<unsigned char>(bytes[i+k]);
                const auto value=floating(bits,true);
                if(!std::isfinite(value))invalid("non-finite coordinate");
                return value;
            };
            points.emplace_back(read(x),read(y));
        }
        return points;
    }
    Ring coordinates(Id id) const {return coordinates(field(id,"x"),field(id,"y"),8000000);}
    Roi area_roi(Id id) const {
        const auto xs=field(id,"x"),ys=field(id,"y");
        const auto& x=at(xs).values;
        const auto& y=at(ys).values;
        if(at(xs).kind!=Node::Array || at(ys).kind!=Node::Array || stream.name(xs)!="[[F" || stream.name(ys)!="[[F" ||
           x.empty() || x.size()!=y.size() || x.size()>1024)
            invalid("invalid AreaROI contour arrays");
#ifdef QUPATHXX_HAS_GEOS
        struct Context {
            GEOSContextHandle_t handle=GEOS_init_r();
            ~Context() {if(handle)GEOS_finish_r(handle);}
        } context;
        if(!context.handle)throw std::bad_alloc();
#endif
        struct Cycle {
            Ring ring;
            Roi roi;
            int sign,winding=0;
            std::size_t owner=0;
        };
        std::vector<Cycle> cycles;
        cycles.reserve(x.size());
        std::size_t total_vertices=0;
        for(std::size_t i=0;i<x.size();++i) {
            poll();
            auto ring=coordinates(x[i],y[i],1000000-total_vertices);
            total_vertices+=ring.size();
            if(total_vertices>2000000/x.size())invalid("AreaROI cycle-pair work exceeds limit");
            const auto closed=[&] {return ring.size()>1 && ring.front().x==ring.back().x && ring.front().y==ring.back().y;};
            if(closed())ring.pop_back();
            if(ring.size()<3)invalid("AreaROI contour requires at least three vertices");
            if(closed())invalid("AreaROI contour has a repeated closing vertex");
            auto roi=Roi::polygon(ring);
            // The extreme vertex gives the orientation of a simple ring without summing its signed area.
            const auto extreme=std::min_element(ring.begin(),ring.end(),[](Point a,Point b) {
                return a.x<b.x || (a.x==b.x && a.y<b.y);
            });
            const auto a=extreme==ring.begin()?ring.back():*(extreme-1);
            const auto b=*extreme;
            const auto c=extreme+1==ring.end()?ring.front():*(extreme+1);
#ifdef QUPATHXX_HAS_GEOS
            const auto sign=GEOSOrientationIndex_r(context.handle,a.x,a.y,b.x,b.y,c.x,c.y);
#else
            const auto cross=(static_cast<long double>(b.x)-a.x)*(static_cast<long double>(c.y)-b.y) -
                             (static_cast<long double>(b.y)-a.y)*(static_cast<long double>(c.x)-b.x);
            const auto sign=(cross>0)-(cross<0);
#endif
            if(sign!=1 && sign!=-1)invalid("invalid AreaROI contour winding");
            cycles.push_back({std::move(ring),std::move(roi),sign});
        }
        std::stable_sort(cycles.begin(),cycles.end(),[](const Cycle& a,const Cycle& b) {return a.roi.area()>b.roi.area();});
        std::vector<PolygonPart> parts;
        for(std::size_t i=0;i<cycles.size();++i) {
            poll();
            auto& cycle=cycles[i];
            auto parent=cycles.size();
            for(std::size_t j=0;j<i;++j) {
                poll();
                if(cycles[j].roi.covers(cycle.roi))parent=j;
                else if(cycles[j].roi.boolean_operation(cycle.roi,BooleanOp::Intersection))
                    invalid("AreaROI contours cross without containment");
            }
            const auto before=parent==cycles.size()?0:cycles[parent].winding;
            cycle.winding=before+cycle.sign;
            if(before==0) {
                cycle.owner=parts.size();
                parts.emplace_back(std::move(cycle.ring));
            } else {
                cycle.owner=cycles[parent].owner;
                if(cycle.winding==0)parts[cycle.owner].holes.push_back(std::move(cycle.ring));
            }
        }
        if(parts.empty())invalid("empty AreaROI");
        poll();
        return Roi::multipolygon(std::move(parts));
    }
    Json roi_json(const Roi& roi) const {
        Json out;auto paths=roi.paths();
        auto point=[](Point p){return Json::array({p.x,p.y});};
        if(roi.kind()==RoiKind::Points) {
            out["type"]=paths[0].size()==1?"Point":"MultiPoint";
            if(paths[0].size()==1)out["coordinates"]=point(paths[0][0]);
            else {out["coordinates"]=Json::array();for(auto p:paths[0])out["coordinates"].push_back(point(p));}
        } else if(roi.kind()==RoiKind::Polyline) {
            out["type"]="LineString";out["coordinates"]=Json::array();for(auto p:paths[0])out["coordinates"].push_back(point(p));
        } else {
            auto ring=[&](const Ring& path) {Json value=Json::array();for(auto p:path)value.push_back(point(p));value.push_back(point(path.front()));return value;};
            Json polygons=Json::array();
            auto parts=roi.polygon_parts();
            if(parts.empty())parts.emplace_back(paths[0]); // Analytic rectangle/ellipse transport.
            for(const auto& part:parts) {
                Json rings=Json::array({ring(part.shell)});
                for(const auto& hole:part.holes)rings.push_back(ring(hole));
                polygons.push_back(std::move(rings));
            }
            out=roi.kind()==RoiKind::MultiPolygon?Json{{"type","MultiPolygon"},{"coordinates",std::move(polygons)}}:Json{{"type","Polygon"},{"coordinates",std::move(polygons[0])}};
            if(roi.kind()==RoiKind::Rectangle || roi.kind()==RoiKind::Ellipse) {const auto b=roi.bounds();out["qupathxx"]={{"kind",roi.kind()==RoiKind::Rectangle?"rectangle":"ellipse"},{"bounds",Json::array({b.x,b.y,b.width,b.height})}};}
        }
        return out;
    }
    Json geometry(Id id) {
        if(!id)invalid("missing ROI");
        const auto c=int_field(id,"c"),z=int_field(id,"z"),t=int_field(id,"t");
        if(c < -1 || c>=65536 || z<0 || z>=65536 || t<0 || t>=65536)invalid("image plane index exceeds limits");
        auto result=[&]() -> Json {
        const auto name=stream.name(id);
        if(name=="qupath.lib.roi.RectangleROI$SerializationProxy" || name=="qupath.lib.roi.EllipseROI$SerializationProxy") {
            const auto x=double_field(id,"x"),y=double_field(id,"y"),x2=double_field(id,"x2"),y2=double_field(id,"y2");const Rect b{x,y,x2-x,y2-y};
            return roi_json(name.find("RectangleROI")!=std::string::npos?Roi::rectangle(b):Roi::ellipse(b));
        }
        if(name=="qupath.lib.roi.PolygonROI$SerializationProxy") {
            bool normalized=false;
            auto polygon=qupath_saved_polygon(coordinates(id),normalized,cancelled);
            if(normalized)issue("polygon_vertex_touches_normalized","Saved PolygonROI vertex-touch walk decomposed without moving coordinates; stored measurements retained");
            return roi_json(polygon);
        }
        if(name=="qupath.lib.roi.AreaROI$SerializationProxy")return roi_json(area_roi(id));
        if(name=="qupath.lib.roi.PolylineROI$SerializationProxy")return roi_json(Roi::polyline(coordinates(id)));
        if(name=="qupath.lib.roi.LineROI$SerializationProxy")
            return roi_json(Roi::polyline({{double_field(id,"x"),double_field(id,"y")},
                                          {double_field(id,"x2"),double_field(id,"y2")}}));
        if(name=="qupath.lib.roi.PointsROI$SerializationProxy")return roi_json(Roi::points(coordinates(id)));
        if(name=="qupath.lib.roi.GeometryROI$WKBSerializationProxy") {
            const auto wkb=field(id,"wkb");if(stream.name(wkb)!="[B")invalid("invalid WKB byte array");return Wkb(at(wkb).bytes).decode();
        }
        invalid("unsupported ROI representation: "+name);
        }();
        if(c!=-1 || z!=0 || t!=0)result["plane"]={{"c",c},{"z",z},{"t",t}};
        return result;
    }
    class Wkb {
        const std::string& bytes;std::size_t pos=0,points=0;unsigned depth=0;
        std::uint64_t uint(unsigned n,bool little) {
            if(n>bytes.size()-pos)invalid("truncated WKB");std::uint64_t v=0;
            for(unsigned i=0;i<n;++i) {auto b=static_cast<unsigned char>(bytes[pos++]);if(little)v|=std::uint64_t(b)<<(8*i);else v=(v<<8)|b;}return v;
        }
        Json point(bool little) {if(++points>1000000)invalid("too many WKB points");auto x=floating(uint(8,little)),y=floating(uint(8,little));if(!std::isfinite(x) || !std::isfinite(y))invalid("non-finite WKB point");return Json::array({x,y});}
        Json sequence(bool little) {const auto n=uint(4,little);if(n>1000000-points || n>(bytes.size()-pos)/16)invalid("invalid WKB coordinate count");Json out=Json::array();for(std::size_t i=0;i<n;++i)out.push_back(point(little));return out;}
        Json value() {
            if(depth>=32)invalid("WKB nesting exceeds 32 levels");++depth;
            const auto endian=uint(1,false);if(endian>1)invalid("invalid WKB byte order");const bool little=endian==1;
            const auto type=uint(4,little);Json out;
            if(type==1)out={{"type","Point"},{"coordinates",point(little)}};
            else if(type==2)out={{"type","LineString"},{"coordinates",sequence(little)}};
            else if(type==3) {auto n=uint(4,little);if(n>1000000 || n>(bytes.size()-pos)/4)invalid("invalid WKB ring count");Json rings=Json::array();while(n--)rings.push_back(sequence(little));out={{"type","Polygon"},{"coordinates",std::move(rings)}};}
            else if(type>=4 && type<=6) {
                auto n=uint(4,little);if(n>1000000 || n>(bytes.size()-pos)/5)invalid("invalid WKB part count");Json coordinates=Json::array();
                const std::string child=type==4?"Point":type==5?"LineString":"Polygon";
                while(n--) {auto part=value();if(part.at("type")!=child)invalid("incompatible WKB multipart member");coordinates.push_back(std::move(part["coordinates"]));}
                out={{"type",type==4?"MultiPoint":type==5?"MultiLineString":"MultiPolygon"},{"coordinates",std::move(coordinates)}};
            } else invalid("unsupported WKB geometry type");
            --depth;return out;
        }
    public:
        explicit Wkb(const std::string& input):bytes(input) {}
        Json decode() {auto out=value();if(pos!=bytes.size())invalid("trailing WKB bytes");return out;}
    };
    void grid(Id id) {
        if(!id)return;
        if(stream.name(id)!="qupath.lib.objects.hierarchy.DefaultTMAGrid")invalid("unsupported saved TMA grid representation");
        const auto rows=int_field(id,"gridHeight"),columns=int_field(id,"gridWidth");
        if(rows<=0 || columns<=0 || columns>10000 || rows>10000/columns)invalid("empty, oversized or invalid saved TMA grid dimensions");
        const auto cores=list(field(id,"cores"),10000);
        if(cores.size()!=std::size_t(rows)*std::size_t(columns))invalid("saved TMA grid dimensions disagree with its core count");
        TmaGridOptions options;options.rows=std::size_t(rows);options.columns=std::size_t(columns);tma_grid=TmaCodec::grid(options);
        for(std::size_t i=0;i<cores.size();++i) {
            if(stream.name(cores[i])!="qupath.lib.objects.TMACoreObject")invalid("saved TMA grid contains a non-core object");
            if(!tma_slots.emplace(cores[i],std::make_pair(i/options.columns,i%options.columns)).second)invalid("duplicate saved TMA grid core reference");
        }
    }
    Json object(Id id,unsigned depth,bool root=false) {
        if(depth>32 || ++count>1000000)invalid("hierarchy exceeds object/depth limit");
        if(!objects.insert(id).second)invalid("cyclic or shared hierarchy object");
        const auto name=stream.name(id);
        const bool tile=name=="qupath.lib.objects.PathTileObject";
        const bool cell=name=="qupath.lib.objects.PathCellObject",detection=tile || name=="qupath.lib.objects.PathDetectionObject",core=name=="qupath.lib.objects.TMACoreObject";
        if(root?name!="qupath.lib.objects.PathRootObject":(!core && !cell && !detection && name!="qupath.lib.objects.PathAnnotationObject"))invalid("unsupported hierarchy object: "+name);
        if(core && !tma_slots.count(id))invalid("TMA core is not listed in the saved grid");
        Data d(stream,extra(id));const auto label=d.object(),color=d.object(),meta=d.object();
        auto attributes=metadata(meta);const auto found=attributes.find("Object ID");if(found==attributes.end())invalid("missing saved object identity");
        const auto uuid=found->second;
        if(uuid.size()!=36)invalid("invalid saved object UUID");
        for(std::size_t i=0;i<uuid.size();++i) {const bool dash=i==8 || i==13 || i==18 || i==23;const auto c=uuid[i];if(dash?c!='-':!((c>='0' && c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))invalid("invalid saved object UUID");}
        attributes.erase(found);
        if(tile) {
            const auto [entry,inserted]=attributes.emplace("qpx.qupath.source-object-type/1",name);
            if(!inserted && entry->second!=name)invalid("saved tile metadata conflicts with its source object type");
        }
        std::string case_id;
        if(core) {
            auto entry=attributes.find("Case ID");
            if(entry==attributes.end()) {const auto legacy=attributes.find("Unique ID");if(legacy!=attributes.end())entry=attributes.emplace("Case ID",legacy->second).first;}
            if(entry!=attributes.end())case_id=entry->second;
        }
        const auto measured=measurements(d.object());
        const auto n=d.integer(4);if(n>1000000)invalid("invalid hierarchy child count");
        Json children=Json::array();for(std::size_t i=0;i<n;++i)children.push_back(object(d.object(),depth+1));
        if(root) {
            if(!attributes.empty() || !measured.empty()) {
                std::map<std::string,double> values;
                for(const auto& item:measured.items()) {
                    const auto& value=item.value();
                    double number;
                    if(value.is_number())number=value.get<double>();
                    else if(value=="NaN")number=std::numeric_limits<double>::quiet_NaN();
                    else if(value=="Infinity")number=std::numeric_limits<double>::infinity();
                    else if(value=="-Infinity")number=-std::numeric_limits<double>::infinity();
                    else invalid("invalid retained root measurement");
                    values.emplace(item.key(),number);
                }
                result.image_properties=std::make_shared<const ObjectProperties>(std::move(attributes),std::move(values));
            }
            d.finish();return children;
        }
        Json properties={{"objectType",cell?"cell":detection?"detection":"annotation"}};
        if(!attributes.empty())properties["metadata"]=std::move(attributes);
        if(!measured.empty())properties["measurements"]=measured;
        properties["name"]=label?text(label):std::string{};
        if(color) {if(stream.name(color)!="java.lang.Integer")invalid("invalid saved object color");properties["color"]=std::int32_t(number(field(color,"value"),'I'));}
        const auto locked=d.object();if(stream.name(locked)!="java.lang.Boolean")invalid("invalid ROI lock flag");
        const auto lock_value=number(field(locked,"value"),'Z');if(lock_value>1)invalid("invalid ROI lock value");if(lock_value)properties["isLocked"]=true;
        const auto cls=classification(d.object());if(!cls.is_null())properties["classification"]=cls;
        const auto roi_id=d.object();auto roi=geometry(roi_id);const auto probability=floating(d.integer(8));
        if(!std::isnan(probability))properties["qupathxx"]={{"classProbability",measurement_json(probability)}};
        if(!children.empty())properties["childObjects"]=std::move(children);
        Json out={{"type","Feature"},{"id",uuid},{"geometry",std::move(roi)},{"properties",std::move(properties)}};
        if(cell) {const auto nucleus=d.object();if(nucleus)out["nucleusGeometry"]=geometry(nucleus);}
        if(core) {
            if(stream.name(roi_id)!="qupath.lib.roi.EllipseROI$SerializationProxy")invalid("saved TMA cores require analytic ellipse ROIs");
            const auto missing=d.integer(1);if(missing>1)invalid("invalid saved TMA missing flag");
            const auto slot=tma_slots.at(id);
            if(!result.tma_cores.emplace(uuid,TmaCodec::core(tma_grid,slot.first,slot.second,bool(missing),case_id)).second)invalid("duplicate saved TMA core identity");
        }
        d.finish();return out;
    }
    ImageAnalysisSettings stain_settings(const std::string& type,const std::string& input) const {
        bounded_utf8(input,32768);StrictJson strict("saved stain settings");Json::sax_parse(input,&strict);const auto root=Json::parse(input);
        if(!root.is_object())invalid("saved stains must be a string map");
        for(const auto& item:root.items()) {
            if(item.key()!="Name" && item.key()!="Background" && item.key()!="Stain 1" && item.key()!="Stain 2" && item.key()!="Stain 3" && item.key()!="Values 1" && item.key()!="Values 2" && item.key()!="Values 3")invalid("unsupported saved stain setting: "+item.key());
            if(!item.value().is_string())invalid("saved stain values must be strings");
        }
        auto vector=[&](const std::string& key) {
            const auto value=root.at(key).get<std::string>();std::istringstream in(value);in.imbue(std::locale::classic());ImageAnalysisSettings::Vector out{};
            if(!(in>>out[0]>>out[1]>>out[2]))invalid("saved stain setting requires three numeric components");in>>std::ws;if(!in.eof())invalid("trailing saved stain components");return out;
        };
        const bool third=root.contains("Stain 3");if(third!=root.contains("Values 3"))invalid("incomplete third stain");
        std::vector<ImageAnalysisSettings::Vector> basis;std::vector<std::string> names;
        for(int i=1;i<=(third?3:2);++i) {basis.push_back(vector("Values "+std::to_string(i)));names.push_back(root.at("Stain "+std::to_string(i)).get<std::string>());}
        return ImageAnalysisSettings(type,basis,vector("Background"),root.at("Name").get<std::string>(),std::move(names));
    }
    using Property=ImageDataValue;
    static constexpr const char* workflow_key="qpx.qupath.workflow-history/1";
    Property::List workflow_history;
    bool is_property_map(Id id,std::string_view name) const {
        return at(id).kind==Node::Object &&
            (name=="java.util.HashMap" || name=="java.util.LinkedHashMap" || name=="java.util.TreeMap" ||
             name=="java.util.Collections$EmptyMap" || name=="java.util.Collections$SingletonMap" ||
             map_wrapper(name) || (name=="java.util.CollSer" && int_field(id,"tag")==3));
    }
    std::vector<std::pair<Id,Id>> property_map(Id id) const {
        id=unwrap_collection(id,map_wrapper,"m");
        const auto name=stream.name(id);std::vector<std::pair<Id,Id>> out;
        if(at(id).kind!=Node::Object)throw UnsupportedProperty("unsupported map class "+name);
        if(name=="java.util.Collections$EmptyMap")return out;
        if(name=="java.util.Collections$SingletonMap")return {{field(id,"k"),field(id,"v")}};
        const bool hash_map=name=="java.util.HashMap" || name=="java.util.LinkedHashMap";
        const bool collser=name=="java.util.CollSer" && int_field(id,"tag")==3;
        const std::vector<Id>* values=nullptr;
        if(hash_map) {
            const auto found=at(id).extras.find("java.util.HashMap");if(found==at(id).extras.end())invalid("missing property map data");values=&found->second;
        } else if(name=="java.util.TreeMap") {
            if(field(id,"comparator"))throw UnsupportedProperty("TreeMap with custom comparator");
            values=&extra(id);
        } else if(collser)values=&extra(id);
        else throw UnsupportedProperty("unsupported map class "+name);
        Data d(stream,*values);
        if(hash_map)d.integer(4); // HashMap writes capacity before size.
        const auto encoded_count=d.integer(4);
        if(collser && encoded_count%2)invalid("odd immutable property map entry count");
        const auto n=collser?encoded_count/2:encoded_count;
        if(n>ImageDataProperties::max_entries)invalid("ImageData map exceeds 4096 entries");
        out.reserve(std::size_t(n));
        for(std::size_t i=0;i<n;++i) {
            const auto key=d.object(),value=d.object();
            out.emplace_back(key,value);
        }
        d.finish();
        return out;
    }
    Property property_scalar(char type,std::uint64_t bits) const {
        if(type=='Z') {if(bits>1)invalid("invalid property boolean");return Property{bool(bits)};}
        if(type=='F' || type=='D')return Property{floating(bits,type=='F')};
        if(type=='C') {
            if(bits>=0xd800 && bits<=0xdfff)throw UnsupportedProperty("isolated UTF-16 character surrogate");
            std::string s;if(bits<128)s+=char(bits);else if(bits<2048) {s+=char(0xc0|(bits>>6));s+=char(0x80|(bits&63));}
            else {s+=char(0xe0|(bits>>12));s+=char(0x80|((bits>>6)&63));s+=char(0x80|(bits&63));}return Property{std::move(s)};
        }
        std::int64_t value=0;
        if(type=='J')std::memcpy(&value,&bits,8);
        else {const unsigned width=type=='B'?8:type=='S'?16:32;value=std::int64_t(bits);if(bits&(std::uint64_t(1)<<(width-1)))value-=(std::int64_t(1)<<width);}
        return Property{value};
    }
    Property property_value(Id id,std::set<Id>& active,std::size_t& nodes,std::size_t depth,bool workflow_parameter=false) const {
        if(depth>ImageDataProperties::max_depth || ++nodes>ImageDataProperties::max_nodes)invalid("ImageData property depth/node limit exceeded");
        if(!id)return {};
        if(at(id).kind==Node::Text)return Property{text(id)};
        if(at(id).kind==Node::Class)throw UnsupportedProperty("unsupported Java class value "+at(id).text);
        if(!active.insert(id).second)throw UnsupportedProperty("cyclic value");
        struct Pop {std::set<Id>& active;Id id;~Pop(){active.erase(id);}} pop{active,id};
        const auto name=stream.name(id);
        if(workflow_parameter && at(id).kind==Node::Enum && name=="qupath.lib.images.ImageData$ImageType") {
            const auto& constant=at(id).text;
            ImageAnalysisSettings validate(constant);
            return Property{Property::Map{{"enum_class",Property{name}},{"constant",Property{constant}}}};
        }
        static const std::pair<const char*,char> wrappers[]={{"Boolean",'Z'},{"Byte",'B'},{"Short",'S'},{"Integer",'I'},{"Long",'J'},{"Float",'F'},{"Double",'D'},{"Character",'C'}};
        for(const auto& item:wrappers)
            if(name==std::string("java.lang.")+item.first)return property_scalar(item.second,number(field(id,"value"),item.second));
        if(at(id).kind==Node::Array) {
            Property::List out;
            if(name.size()<2 || name[0]!='[')invalid("invalid property array");
            if(name[1]=='L' || name[1]=='[') {if(at(id).values.size()>ImageDataProperties::max_entries)invalid("ImageData array exceeds 4096 entries");for(auto item:at(id).values)out.push_back(property_value(item,active,nodes,depth+1,workflow_parameter));}
            else {
                const unsigned width=(name[1]=='B' || name[1]=='Z')?1:(name[1]=='S' || name[1]=='C')?2:(name[1]=='F' || name[1]=='I')?4:8;
                const auto& bytes=at(id).bytes;if(bytes.size()/width>ImageDataProperties::max_entries)invalid("ImageData array exceeds 4096 entries");
                for(std::size_t i=0;i<bytes.size();i+=width) {if(depth+1>ImageDataProperties::max_depth || ++nodes>ImageDataProperties::max_nodes)invalid("ImageData property depth/node limit exceeded");std::uint64_t b=0;for(unsigned j=0;j<width;++j)b=(b<<8)|static_cast<unsigned char>(bytes[i+j]);out.push_back(property_scalar(name[1],b));}
            }
            return Property{std::move(out)};
        }
        if(name=="java.util.ArrayList" || name=="java.util.Arrays$ArrayList" || name=="java.util.Collections$SingletonList" ||
           name=="java.util.Collections$EmptyList" || name=="java.util.LinkedList" || list_wrapper(name) ||
           (name=="java.util.CollSer" && (int_field(id,"tag")==1 || int_field(id,"tag")==4))) {
            const auto items=list(id,ImageDataProperties::max_entries,true);
            Property::List out;
            out.reserve(items.size());
            for(auto item:items)out.push_back(property_value(item,active,nodes,depth+1,workflow_parameter));
            return Property{std::move(out)};
        }
        if(is_property_map(id,name)) {
            const auto items=property_map(id);std::set<std::string> keys;
            for(const auto& [k,v]:items) {if(at(k).kind!=Node::Text)throw UnsupportedProperty("non-string map key");if(!keys.insert(text(k)).second)invalid("duplicate property map key");}
            Property::Map out;for(const auto& [k,v]:items)out.emplace(text(k),property_value(v,active,nodes,depth+1,workflow_parameter));return Property{std::move(out)};
        }
        throw UnsupportedProperty("unsupported class "+name);
    }
    void properties(Id id) {
        Property::Map out;std::set<std::string> keys;std::size_t nodes=1;
        for(const auto& [k,v]:property_map(id)) {
            const auto key=text(k);if(!keys.insert(key).second)invalid("duplicate ImageData property key");if(key=="PROJECT_ENTRY_ID")continue;
            std::set<Id> active{id};try {out.emplace(key,property_value(v,active,nodes,1));}
            catch(const UnsupportedProperty& e) {issue("image_property_dropped","ImageData property '"+key+"' is not migrated: "+e.what());}
        }
        if(!out.empty())result.data_properties=std::make_shared<const ImageDataProperties>(std::move(out));
    }
    Property workflow_text(Id id) const {
        if(!id)return {};
        if(at(id).kind==Node::Text && at(id).text.size()>4096)
            throw UnsupportedProperty("workflow text exceeds 4096 UTF-8 bytes");
        return Property{text(id)};
    }
    Property workflow_step(Id id,std::size_t& nodes) const {
        const auto name=stream.name(id);
        if(name=="qupath.lib.plugins.workflow.RunSavedClassifierWorkflowStep") {
            return Property{Property::Map{{"kind",Property{std::string("saved_classifier")}},
                {"name",workflow_text(field(id,"name"))},{"classifier_path",workflow_text(field(id,"classifierPath"))}}};
        }
        if(name=="qupath.lib.plugins.workflow.DefaultPluginWorkflowStep") {
            Property plugin_class;
            if(const auto cls=field(id,"pluginClass")) {
                if(at(cls).kind!=Node::Class)invalid("invalid saved plugin class value");
                bounded_utf8(at(cls).text,4096);
                plugin_class=Property{at(cls).text};
            }
            return Property{Property::Map{{"kind",Property{std::string("plugin")}},
                {"name",workflow_text(field(id,"name"))},{"plugin_class",std::move(plugin_class)},
                {"arguments",workflow_text(field(id,"arg"))},{"script_before",workflow_text(field(id,"scriptBefore"))},
                {"script_after",workflow_text(field(id,"scriptAfter"))}}};
        }
        if(name=="qupath.lib.plugins.workflow.DefaultScriptableWorkflowStep") {
            std::set<Id> active{id};
            auto parameters=property_value(field(id,"map"),active,nodes,3,true);
            if(!std::holds_alternative<std::monostate>(parameters.value) &&
               !std::holds_alternative<Property::Map>(parameters.value))
                throw UnsupportedProperty("workflow parameters require a string-keyed map");
            return Property{Property::Map{{"kind",Property{std::string("script")}},
                {"name",workflow_text(field(id,"name"))},{"parameters",std::move(parameters)},
                {"script",workflow_text(field(id,"script"))}}};
        }
        if(name=="qupath.lib.plugins.workflow.SimplePluginWorkflowStep") {
            Data data(stream,extra(id));
            if(data.integer(4)!=1)throw UnsupportedProperty("unsupported plugin workflow step version");
            Property::Map fields{{"kind",Property{std::string("plugin")}}};
            for(const auto* key:{"name","plugin_class","arguments","script_before","script_after"})
                fields.emplace(key,workflow_text(data.object()));
            data.finish();
            return Property{std::move(fields)};
        }
        throw UnsupportedProperty("unsupported workflow step class "+name);
    }
    void workflow(Id id) {
        Data data(stream,extra(id));
        if(data.integer(4)!=1)invalid("unsupported workflow version");
        const auto count=data.integer(4);
        if(count>1000000)invalid("too many workflow steps");
        std::string loss=count>ImageDataProperties::max_entries?"workflow exceeds 4096 steps":"";
        std::size_t nodes=0;
        for(std::uint64_t n=0;n<count;++n) {
            poll();
            const auto step=data.object();
            if(!loss.empty())continue;
            try {workflow_history.push_back(workflow_step(step,nodes));}
            catch(const UnsupportedProperty& error) {loss=error.what();}
        }
        data.finish();
        if(!loss.empty()) {
            workflow_history.clear();
            issue("workflow_dropped","Saved workflow history could not be retained: "+loss);
        }
    }
    void retain_workflow() {
        if(workflow_history.empty())return;
        auto values=result.data_properties?result.data_properties->values():Property::Map{};
        if(!values.emplace(workflow_key,Property{std::move(workflow_history)}).second) {
            issue("workflow_dropped","Saved workflow history conflicts with an existing ImageData property");
            return;
        }
        try {result.data_properties=std::make_shared<const ImageDataProperties>(std::move(values));}
        catch(const std::invalid_argument& error) {
            issue("workflow_dropped",std::string("Saved workflow history exceeds ImageData property bounds: ")+error.what());
        }
    }
public:
    explicit Decoder(const Stream& s,const std::atomic<bool>* flag):stream(s),cancelled(flag) {}
    QuPathSavedData decode(const std::vector<Id>& values) {
        if(values.size()<3 || at(values[0]).kind!=Node::Block)invalid("missing data-file version");
        const auto& header=at(values[0]).bytes;const std::string version="Data file version 3";
        if(header.size()!=version.size()+2 || static_cast<unsigned char>(header[0])!=0 || static_cast<unsigned char>(header[1])!=version.size() || header.substr(2)!=version)invalid("unsupported data-file version");
        if(at(values[1]).kind!=Node::Text)invalid("missing server metadata");
        StrictJson strict("QuPath saved server");Json::sax_parse(at(values[1]).text,&strict);const auto server=Json::parse(at(values[1]).text);
        if(server.at("dataVersion")!=3 || server.at("qupathVersion")!="0.7.0")invalid("unsupported saved server version");
        const auto& metadata=server.at("server").at("metadata");result.server_metadata=metadata.dump();
        bool hierarchy=false,eof=false,type_seen=false,stains_seen=false,properties_seen=false,workflow_seen=false;
        std::string image_type="UNSET",stains_text;
        for(std::size_t i=2;i<values.size();++i) {
            const auto id=values[i];if(!id)continue;const auto name=stream.name(id);
            if(at(id).kind==Node::Text && at(id).text=="EOF") {if(i+1!=values.size())invalid("trailing data after EOF");eof=true;break;}
            if(at(id).kind==Node::Class)invalid("unsupported top-level saved record: "+name);
            if(name=="java.util.Locale")continue;
            if(name=="qupath.lib.images.ImageData$ImageType") {if(type_seen)invalid("duplicate saved image type");type_seen=true;image_type=at(id).text;ImageAnalysisSettings validate(image_type);}
            else if(name=="qupath.lib.plugins.workflow.Workflow") {
                if(workflow_seen)invalid("duplicate saved workflow");
                workflow_seen=true;
                workflow(id);
            }
            else if(name=="qupath.lib.objects.hierarchy.PathObjectHierarchy") {
                if(hierarchy)invalid("multiple hierarchies");hierarchy=true;
                grid(field(id,"tmaGrid"));
                Json collection={{"type","FeatureCollection"},{"features",object(field(id,"rootObject"),0,true)}};
                if(result.tma_cores.size()!=tma_slots.size())invalid("saved TMA grid references a core absent from the hierarchy");
                if(!class_definitions.empty()) {
                    Json definitions=Json::array();
                    for(const auto& [name,c]:class_definitions)definitions.push_back({{"name",name},{"parent",c.parent},{"color",c.color},{"argb",c.color_argb()?Json(*c.color_argb()):Json(nullptr)}});
                    collection["qupathxx"]={{"version",2},{"coordinateSpace","image-pixels"},{"origin","top-left"},{"imageWidth",metadata.at("width")},{"imageHeight",metadata.at("height")},{"classes",std::move(definitions)}};
                }
                result.geojson=collection.dump();if(result.geojson.size()>256ull*1024*1024)invalid("decoded geometry exceeds 256 MiB");
            } else if(is_property_map(id,name)) {
                if(properties_seen)invalid("duplicate ImageData property map");
                properties_seen=true;
                try {properties(id);}
                catch(const UnsupportedProperty& error) {invalid(error.what());}
            }
            else if(name=="qupath.lib.color.ColorDeconvolutionStains") {
                if(stains_seen)invalid("duplicate saved stain settings");stains_seen=true;Data d(stream,extra(id));if(d.integer(4)!=1)invalid("unsupported stain settings version");const auto text_id=d.object();if(at(text_id).kind!=Node::Text)invalid("saved stains must contain text");stains_text=at(text_id).text;d.finish();
            }
            else invalid("unsupported top-level saved record: "+name);
        }
        if(!hierarchy || !eof)invalid("missing hierarchy or terminal EOF record");
        retain_workflow();
        auto settings=stains_seen?stain_settings(image_type,stains_text):ImageAnalysisSettings(image_type);if(!settings.empty())result.image_settings=std::move(settings);return std::move(result);
    }
};
}
std::optional<double> saved_qupath_length_scale(std::string_view unit) {
    if(unit=="nm")return 1e-3;
    if(unit==u8"\u00b5m" || unit==u8"\u03bcm" || unit=="um")return 1;
    if(unit=="mm")return 1e3;
    if(unit=="cm")return 1e4;
    if(unit=="m")return 1e6;
    return std::nullopt;
}
ImageAxisCalibration decode_qupath_axis_calibration(const nlohmann::json& z_calibration,
                                                     const nlohmann::json& time_calibration) {
    std::optional<double> z;
    if(z_calibration.contains("zSpacing")) {
        const auto& quantity=z_calibration.at("zSpacing");
        if(!quantity.is_object() || !quantity.at("unit").is_string() || !quantity.at("value").is_number())
            invalid("invalid saved Z spacing quantity");
        const auto value=quantity.at("value").get<double>();
        if(!std::isfinite(value) || value<=0)invalid("invalid saved Z spacing");
        const auto& unit=quantity.at("unit").get_ref<const std::string&>();
        if(unit!="z-slice") {
            const auto scale=saved_qupath_length_scale(unit);
            if(!scale)invalid("unsupported saved Z spacing unit");
            const auto micrometers=value * *scale;
            if(!std::isfinite(micrometers) || micrometers<=0)invalid("saved Z spacing unit conversion is not representable");
            z=micrometers;
        }
    }
    double factor=1;
    if(time_calibration.contains("timeUnit")) {
        if(!time_calibration.at("timeUnit").is_string())invalid("invalid saved time unit");
        const auto unit=time_calibration.at("timeUnit").get<std::string>();
        static const std::map<std::string,double> factors{
            {"NANOSECONDS",1e-9},{"MICROSECONDS",1e-6},{"MILLISECONDS",1e-3},{"SECONDS",1},
            {"MINUTES",60},{"HOURS",3600},{"DAYS",86400}};
        const auto found=factors.find(unit);
        if(found==factors.end())invalid("unsupported saved time unit");
        factor=found->second;
    }
    std::vector<double> times;
    if(time_calibration.contains("timepoints")) {
        const auto& values=time_calibration.at("timepoints");
        if(!values.is_array() || values.size()>ImageAxisCalibration::max_timepoints)
            invalid("invalid saved timestamp array");
        if(!values.empty() && !time_calibration.contains("timeUnit"))
            invalid("saved timestamps require an explicit time unit");
        times.reserve(values.size());
        for(const auto& value:values) {
            if(!value.is_number())invalid("invalid saved timestamp");
            const auto input=value.get<double>(),seconds=input*factor;
            if(!std::isfinite(input) || !std::isfinite(seconds) || (input!=0 && seconds==0))
                invalid("saved timestamp unit conversion is not representable");
            times.push_back(seconds);
        }
    }
    return ImageAxisCalibration(z,std::move(times));
}
QuPathSavedData decode_qupath_saved_data(const std::string& bytes,const std::atomic<bool>* cancelled) {
    try {Stream stream(bytes,cancelled);std::vector<Id> values;while(!stream.done()) {if(values.size()>=1024)invalid("too many top-level records");values.push_back(stream.value());}return Decoder(stream,cancelled).decode(values);}
    catch(const Json::exception& e) {invalid(std::string("invalid saved metadata: ")+e.what());}
}
}
#else
namespace qpx::detail {
QuPathSavedData decode_qupath_saved_data(const std::string&,const std::atomic<bool>*) {throw std::runtime_error("QuPath saved-data import requires project and interchange support");}
}
#endif
