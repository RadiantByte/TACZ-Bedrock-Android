#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <glm/glm.hpp>

namespace tacz::model::hole {
inline constexpr size_t JavaLayerCapacity=16384, Capacity=JavaLayerCapacity;
inline constexpr uint16_t NoPbr=65535;
// SingleBlock VS 686c957338d28977: bit15 is a half-texel flag, not a UV bit.
inline double decodeSingleBlockUV(uint16_t word) {
    return double((uint32_t(word)<<1)&65534)/65535.
        +double((word>>15)&1)/16384.-1./32768.;
}
// CPU specification for tests; production uses native Tessellator::end(UVBias).
// Education 10342c9f0 / Windows 1459cbc80: flag is equality with the minimum
// coordinate of the entire quad, NOT a function of a single coordinate alone.
inline uint16_t nativeBiasUVWord(float uv,float quadMinimum) {
    auto quantized=uint16_t(std::lround(std::clamp(uv,0.f,1.f)*65535.f));
    return uint16_t((quantized>>1)|(uv==quadMinimum ? 0x8000 : 0));
}
struct Message {
    int32_t dimension=0;
    glm::ivec3 block{};
    glm::dvec3 hit{};
    uint8_t face=0; // Bedrock/Java: down, up, north, south, west, east
    bool incendiary=false;
    std::string ammo,gun,display;
};
inline bool recipient(int dimension,glm::dvec3 playerPosition,Message const& m,double maxDistance=32.) {
    if (dimension!=m.dimension) return false;
    if (maxDistance<=0.) return true;
    auto centre=glm::floor(playerPosition)+glm::dvec3(.5);
    auto delta=centre-m.hit;
    return glm::dot(delta,delta)<maxDistance*maxDistance;
}
inline bool eligible(bool blockHit,bool explosion,bool cancelled,bool target) {
    return blockHit && !explosion && !cancelled && !target;
}
// Versioned, bounded LE protocol, independent of engine streams for round-trip tests.
inline std::string encode(Message const& m) {
    if (m.face>5) return {};
    std::string out;
    auto put=[&]<class T>(T v) { for (auto b:std::bit_cast<std::array<uint8_t,sizeof(T)>>(v)) out+=char(b); };
    uint8_t const packedFace=uint8_t(m.face|(m.incendiary ? 0x80u : 0u));
    put(uint8_t{1}); put(m.dimension); put(packedFace);
    for (int i=0;i<3;++i) put(int32_t(m.block[i]));
    for (int i=0;i<3;++i) put(m.hit[i]);
    for (auto const* id:{&m.ammo,&m.gun,&m.display}) {
        if (id->size()>256) return {};
        put(uint16_t(id->size())); out+=*id;
    }
    return out;
}
inline std::optional<Message> decode(std::string_view bytes) {
    if (bytes.size()<48 || bytes.size()>816) return {};
    size_t at=0;
    auto get=[&]<class T>() {
        std::array<uint8_t,sizeof(T)> v{};
        for (auto& b:v) b=uint8_t(bytes[at++]);
        return std::bit_cast<T>(v);
    };
    if (get.operator()<uint8_t>()!=1) return {};
    Message m; m.dimension=get.operator()<int32_t>();
    uint8_t const rawFace=get.operator()<uint8_t>();
    m.incendiary=(rawFace&0x80u)!=0;
    m.face=rawFace&0x7Fu;
    if (m.face>5) return {};
    for (int i=0;i<3;++i) m.block[i]=get.operator()<int32_t>();
    for (int i=0;i<3;++i) {
        m.hit[i]=get.operator()<double>();
        if (!std::isfinite(m.hit[i]) || std::abs(m.hit[i]-double(m.block[i]))>2.) return {};
    }
    for (auto* id:{&m.ammo,&m.gun,&m.display}) {
        if (at+2>bytes.size()) return {};
        auto n=get.operator()<uint16_t>();
        if (n>256 || at+n>bytes.size()) return {};
        *id=bytes.substr(at,n); at+=n;
    }
    if (at!=bytes.size()) return {};
    return m;
}
inline int64_t lifetime(int config,uint32_t random) {
    config=std::max(config,0);
    return config<=1 ? config : int64_t(config)+random%uint32_t(config/2);
}
inline int light(int64_t age) { return int(std::max<int64_t>(15-std::max<int64_t>(age,0)/2,0)); }
inline glm::vec2 lightUV(int64_t age) {
    auto n=light(age); return {0.f,float((n<<4)|n)/65535.f};
}
inline float alpha(int64_t age,int64_t life,double threshold) {
    if (life<=0 || age>=life) return 0;
    threshold=std::clamp(threshold,0.,1.);
    if (threshold==1.) return .9f; // Java's endpoint produces 0/0; retain until expiry, never NaN.
    auto start=threshold*double(life);
    return .9f*float(1.-std::max(double(age)-start,0.)/(double(life)-start));
}
inline glm::vec3 colour(std::string_view text) {
    if (text.size()!=7 || text[0]!='#') return glm::vec3(1);
    uint32_t n=0;
    for (char c:text.substr(1)) {
        int v=c>='0'&&c<='9' ? c-'0' : c>='a'&&c<='f' ? c-'a'+10 : c>='A'&&c<='F' ? c-'A'+10 : -1;
        if (v<0) return glm::vec3(1);
        n=(n<<4)|uint32_t(v);
    }
    return {float((n>>16)&255)/255,float((n>>8)&255)/255,float(n&255)/255};
}
inline glm::vec3 javaLightTexture(int light) {
    float f=float(std::clamp(light,0,15))/15.f;
    float b=f/(4.f-3.f*f);
    return {b,b*((b*.6f+.4f)*.6f+.4f),b*(b*b*.6f+.4f)};
}
inline glm::vec3 tint(glm::vec3 tracer,int64_t age) {
    int L=light(age);
    return tracer*(float(L)/15.f)*javaLightTexture(L);
}
inline constexpr std::array<glm::vec3,6> normals={glm::vec3{0,-1,0},{0,1,0},{0,0,-1},{0,0,1},{-1,0,0},{1,0,0}};
// Dynamic per-particle normal offset matching TACZ 1.2.0-hotfix BulletHoleParticle (#792): [0.005, 0.010].
inline glm::vec3 randomOffset(uint8_t face,float unitRandom) {
    float const clamped=std::isfinite(unitRandom) ? std::clamp(unitRandom,0.f,1.f) : 0.f;
    return normals[std::min<uint8_t>(face,5)]*(clamped*0.005f+0.005f);
}
// Direction.getRotation applied to (-1,0,-1),(-1,0,1),(1,0,1),(1,0,-1) scaled by 0.05 (lift moved to randomOffset).
inline std::array<glm::vec3,4> vertices(uint8_t face) {
    auto rotate=[&](glm::vec3 p) {
        switch (face) {
        case 0: return glm::vec3{p.x,-p.y,-p.z};
        case 1: return p;
        case 2: return glm::vec3{-p.x,-p.z,-p.y};
        case 3: return glm::vec3{p.x,-p.z,p.y};
        case 4: return glm::vec3{-p.y,-p.z,p.x};
        default: return glm::vec3{p.y,-p.z,-p.x};
        }
    };
    return {rotate({-.05f,0.f,-.05f}),rotate({-.05f,0.f,.05f}),
        rotate({.05f,0.f,.05f}),rotate({.05f,0.f,-.05f})};
}
inline glm::vec4 patch(glm::vec4 sprite,unsigned u,unsigned v) {
    // Bedrock destruction sprites have independent normalized U/V extents
    // (including native crops). Java's U-for-both shortcut assumes a square
    // atlas/sprite and can sample a neighbouring colour tile on Bedrock.
    glm::vec2 density{(sprite.z-sprite.x)/16.f,(sprite.w-sprite.y)/16.f};
    glm::vec2 origin=glm::vec2(sprite)+glm::vec2{float(u%16),float(v%16)}*density;
    return {origin,origin+density};
}
enum class Removal { Keep,Air,Empty,Bounds,Expired };
inline char const* reason(Removal r) {
    switch(r) { case Removal::Air:return "air"; case Removal::Empty:return "empty-shape";
    case Removal::Bounds:return "bounds-miss"; case Removal::Expired:return "lifetime"; default:return "keep"; }
}
inline Removal removal(bool air,glm::dvec3 min,glm::dvec3 max,glm::dvec3 hit) {
    if (air) return Removal::Air;
    for (int i=0;i<3;++i) if (!std::isfinite(min[i]) || !std::isfinite(max[i])) return Removal::Empty;
    if (min.x>=max.x || min.y>=max.y || min.z>=max.z) return Removal::Empty;
    for (int i=0;i<3;++i) if (hit[i]+.1<=min[i] || hit[i]-.1>=max[i]) return Removal::Bounds;
    return Removal::Keep;
}
struct Scope {
    uint64_t world=0,resources=0; int dimension=0;
    bool operator==(Scope const&) const=default;
};
template<class T> struct Pool {
    std::deque<T> values;
    Scope scope;
    bool sync(Scope next) { if (scope==next) return false; values.clear(); scope=next; return true; }
    bool push(T value) {
        bool evicted=values.size()==Capacity;
        if (evicted) values.pop_front();
        values.push_back(std::move(value)); return evicted;
    }
};
// Only named flags; exactly one native mesh submission, including exception unwinding.
class SingleBlockScope {
    bool& moving; bool& masked; bool oldMoving,oldMasked;
public:
    SingleBlockScope(bool& m,bool& a):moving(m),masked(a),oldMoving(m),oldMasked(a) { moving=true; masked=false; }
    ~SingleBlockScope() { masked=oldMasked; moving=oldMoving; }
    SingleBlockScope(SingleBlockScope const&)=delete;
    SingleBlockScope& operator=(SingleBlockScope const&)=delete;
};
} // namespace tacz::model::hole
