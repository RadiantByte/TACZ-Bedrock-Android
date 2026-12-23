#include "model/ScopeWindow.h"
#include "model/AttachmentPlacement.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>

namespace tacz::model::scope {
namespace {
constexpr double epsilon=1e-10;
bool parsePositiveIndexSuffix(std::string_view suffix, int& outValue) {
    if (suffix.empty()) return false;
    int value = 0;
    for (char c : suffix) {
        if (c < '0' || c > '9') return false;
        if (value > (std::numeric_limits<int>::max() - (c - '0')) / 10) return false;
        value = value * 10 + (c - '0');
    }
    outValue = value;
    return true;
}
struct PreparedMask {
    Polygon const* polygon;
    glm::dvec2 lo, hi;
    std::vector<glm::dvec3> edges;
    bool certified = true;
};
double cross(glm::dvec2 a,glm::dvec2 b) { return a.x*b.y-a.y*b.x; }
double area(Polygon const& p) {
    double a=0;
    for (size_t i=0;i<p.size();++i) a+=cross(p[i],p[(i+1)%p.size()]);
    return a*.5;
}
Polygon clean(Polygon p) {
    size_t count=0;
    for (size_t i=0;i<p.size();++i) {
        auto v=p[i];
        if (!std::isfinite(v.x) || !std::isfinite(v.y)) return {};
        if (!count || glm::length(v-p[count-1])>epsilon) p[count++]=v;
    }
    p.resize(count);
    if (p.size()>1 && glm::length(p.front()-p.back())<=epsilon) p.pop_back();
    if (p.size()<3 || std::abs(area(p))<=epsilon) return {};
    if (area(p)<0) std::reverse(p.begin(),p.end());
    return p;
}
struct Point { Vertex v; glm::dvec4 clip; };
// Most clipped triangles have <= 7 corners. An overflow vector preserves the
// unbounded convex-polygon contract for arbitrary input masks.
class Face {
    std::array<Point,12> small;
    std::vector<Point> large;
    size_t count=0;
public:
    Face()=default;
    Face(Face const& other) : large(other.large),count(other.count) {
        if (large.empty()) std::copy_n(other.small.begin(),count,small.begin());
    }
    Face(Face&& other) noexcept : large(std::move(other.large)),count(other.count) {
        if (large.empty()) std::copy_n(other.small.begin(),count,small.begin());
    }
    Face& operator=(Face&& other) noexcept {
        count=other.count; large=std::move(other.large);
        if (large.empty()) std::copy_n(other.small.begin(),count,small.begin());
        return *this;
    }
    Face& operator=(Face const& other) { Face copy(other); *this=std::move(copy); return *this; }
    bool empty() const { return count==0; }
    size_t size() const { return count; }
    void reserve(size_t n) {
        if (n<=small.size() || !large.empty()) return;
        large.reserve(n); large.insert(large.end(),small.begin(),small.begin()+count);
    }
    Point const* begin() const { return large.empty() ? small.data() : large.data(); }
    Point const* end() const { return begin()+count; }
    Point const& operator[](size_t i) const { return begin()[i]; }
    Point const& back() const { return (*this)[count-1]; }
    void push_back(Point const& point) {
        if (large.empty() && count<small.size()) small[count++]=point;
        else {
            if (large.empty()) { large.reserve(count*2); large.insert(large.end(),small.begin(),small.end()); }
            large.push_back(point); ++count;
        }
    }
};
Point mix(Point const& a,Point const& b,double t) {
    return {{glm::vec3(glm::mix(glm::dvec3(a.v.pos),glm::dvec3(b.v.pos),t)),
        glm::vec2(glm::mix(glm::dvec2(a.v.uv),glm::dvec2(b.v.uv),t)),
        glm::vec3(glm::mix(glm::dvec3(a.v.normal),glm::dvec3(b.v.normal),t))},glm::mix(a.clip,b.clip,t)};
}
template<class Distance> Face half(Face const& p,Distance distance) {
    Face out;
    if (p.empty()) return out;
    out.reserve(p.size()+1);
    auto a=p.back(); auto da=distance(a.clip);
    for (auto const& b:p) {
        auto db=distance(b.clip);
        if ((da>=0)!=(db>=0)) out.push_back(mix(a,b,std::clamp(da/(da-db),0.,1.)));
        if (db>=0) out.push_back(b);
        a=b; da=db;
    }
    return out;
}
Face near(Face p) {
    if (std::all_of(p.begin(),p.end(),[](auto const& v) {
        return v.clip.w>=1e-6 && v.clip.z>=0 && v.clip.z<=v.clip.w;
    })) return p;
    p=half(p,[](auto c) { return c.w-1e-6; });
    p=half(p,[](auto c) { return c.z; });
    return half(p,[](auto c) { return c.w-c.z; });
}
glm::dvec3 line(glm::dvec2 a,glm::dvec2 b) {
    return {a.y-b.y,b.x-a.x,cross(a,b)};
}
Face edge(Face const& p,glm::dvec3 l,bool inside) {
    return half(p,[&](auto c) { return (l.x*c.x+l.y*c.y+l.z*c.w)*(inside ? 1. : -1.); });
}
Polygon projected(Face const& p) {
    Polygon out; out.reserve(p.size());
    for (auto const& v:p) out.emplace_back(v.clip.x/v.clip.w,v.clip.y/v.clip.w);
    return clean(std::move(out));
}
void emit(Face const& p,std::vector<Vertex>& out) {
    if (p.size()<3) return;
    for (size_t i=1;i+1<p.size();++i) {
        auto a=p[0].v,b=p[i].v,c=p[i+1].v;
        auto n=glm::cross(b.pos-a.pos,c.pos-a.pos);
        if (glm::dot(n,n)<1e-20f) continue;
        std::array<glm::dvec2,3> projectedTriangle;
        bool finite=true;
        for (size_t k=0;k<3;++k) {
            auto const& v=p[k==0 ? 0 : k==1 ? i : i+1];
            projectedTriangle[k]={v.clip.x/v.clip.w,v.clip.y/v.clip.w};
            finite&=std::isfinite(projectedTriangle[k].x) && std::isfinite(projectedTriangle[k].y);
        }
        auto x=projectedTriangle[0],y=projectedTriangle[1],z=projectedTriangle[2];
        if (!finite || glm::length(x-y)<=epsilon || glm::length(y-z)<=epsilon || glm::length(z-x)<=epsilon
            || std::abs((cross(x,y)+cross(y,z)+cross(z,x))*.5)<=epsilon) continue;
        out.insert(out.end(),{a,b,c,c});
    }
}
Face face(std::span<Vertex const> q,glm::mat4 const& m) {
    Face p; p.reserve(q.size());
    for (auto const& v:q) {
        auto c=glm::dmat4(m)*glm::dvec4(v.pos,1);
        for (int i=0;i<4;++i) if (!std::isfinite(c[i])) return {};
        p.push_back({v,c});
    }
    return p;
}
std::vector<PreparedMask> prepareMasks(Window const& window,
    glm::dvec3 (*mkLine)(glm::dvec2, glm::dvec2),
    Polygon (*mkClean)(Polygon),
    double (*mkArea)(Polygon const&)) {
    std::vector<PreparedMask> masks;
    for (auto const& polygon : window) {
        if (mkClean(polygon).empty()) continue;
        PreparedMask mask{&polygon, polygon.front(), polygon.front(), {}};
        for (size_t i = 0; i < polygon.size(); ++i) {
            mask.lo = glm::min(mask.lo, polygon[i]);
            mask.hi = glm::max(mask.hi, polygon[i]);
            mask.edges.push_back(mkLine(polygon[i], polygon[(i + 1) % polygon.size()]));
            mask.certified &= cross(polygon[(i + 1) % polygon.size()] - polygon[i],
                polygon[(i + 2) % polygon.size()] - polygon[(i + 1) % polygon.size()]) >= 0;
        }
        mask.certified &= mkArea(polygon) > epsilon;
        masks.push_back(std::move(mask));
    }
    return masks;
}
}
Polygon intersect(Polygon subject,Polygon const& convex) {
    subject=clean(std::move(subject)); auto mask=clean(convex);
    if (mask.empty()) return {};
    for (size_t i=0;i<mask.size() && !subject.empty();++i) {
        auto l=line(mask[i],mask[(i+1)%mask.size()]); Polygon out;
        auto a=subject.back(); double da=glm::dot(l,glm::dvec3(a,1));
        for (auto b:subject) {
            double db=glm::dot(l,glm::dvec3(b,1));
            if ((da>=0)!=(db>=0)) out.push_back(glm::mix(a,b,da/(da-db)));
            if (db>=0) out.push_back(b);
            a=b; da=db;
        }
        subject=clean(std::move(out));
    }
    return subject;
}
Window difference(Polygon subject,Polygon const& convex) {
    subject=clean(std::move(subject)); auto mask=clean(convex);
    if (subject.empty()) return {};
    if (mask.empty()) return {subject};
    Window out;
    for (size_t i=0;i<mask.size() && !subject.empty();++i) {
        auto a=mask[i],b=mask[(i+1)%mask.size()];
        // A large half-plane polygon would lose precision: split the subject itself.
        auto split=[&](bool inside) {
            Polygon result; auto l=line(a,b)*(inside ? 1. : -1.);
            auto v=subject.back(); double dv=glm::dot(l,glm::dvec3(v,1));
            for (auto w:subject) {
                double dw=glm::dot(l,glm::dvec3(w,1));
                if ((dv>=0)!=(dw>=0)) result.push_back(glm::mix(v,w,dv/(dv-dw)));
                if (dw>=0) result.push_back(w);
                v=w; dv=dw;
            }
            return clean(std::move(result));
        };
        auto outside=split(false),inside=split(true);
        if (!outside.empty()) out.push_back(std::move(outside));
        subject=std::move(inside);
    }
    return out;
}
Window projectQuads(std::span<Vertex const> quads,glm::mat4 const& m) {
    Window out;
    for (size_t i=0;i+4<=quads.size();i+=4) {
        auto p=projected(near(face(quads.subspan(i,4),m)));
        if (!p.empty()) out.push_back(std::move(p));
    }
    return out;
}
Polygon eyeBox(glm::vec3 origin,glm::mat4 const& projection,float p) {
    if (!std::isfinite(p) || p<=0) return {};
    double radius=80*std::clamp(p,0.f,1.f); Polygon out;
    for (int j=0;j<90;++j) {
        double a=j*2*std::numbers::pi/90;
        auto c=glm::dmat4(projection)*glm::dvec4(origin.x*16*90+std::cos(a)*radius,
            origin.y*16*90+std::sin(a)*radius,-90,1);
        if (c.w<=1e-6 || !std::isfinite(c.w)) return {};
        out.emplace_back(c.x/c.w,c.y/c.w);
    }
    return clean(std::move(out));
}
Window intersect(Window const& w,Polygon const& convex) {
    Window out;
    for (auto const& p:w) {
        auto q=intersect(p,convex);
        if (!q.empty()) out.push_back(std::move(q));
    }
    return out;
}
Cut subtract(std::span<Vertex const> quads,glm::mat4 const& m,Window const& window) {
    Cut result;
    auto masks = prepareMasks(window, &line, &clean, &area);
    for (size_t q=0;q+4<=quads.size();q+=4) for (auto indices:{std::array<size_t,3>{0,1,2},{0,2,3}}) {
        ++result.stats.triangles;
        std::array<Vertex,3> triangle{quads[q+indices[0]],quads[q+indices[1]],quads[q+indices[2]]};
        auto source=face(triangle,m),p=near(source); auto projectedSource=projected(p);
        bool affected=p.size()!=3;
        if (!affected && source.size()==3) for (size_t i=0;i<3;++i) affected|=p[i].clip!=source[i].clip;
        if (!affected && !projectedSource.empty()) {
            auto lo=projectedSource.front(),hi=lo;
            for (auto v:projectedSource) { lo=glm::min(lo,v); hi=glm::max(hi,v); }
            bool distant=true;
            for (auto const& mask:masks)
                if (lo.x<mask.hi.x && mask.lo.x<hi.x && lo.y<mask.hi.y && mask.lo.y<hi.y) { distant=false; break; }
            if (distant) {
                result.affected.push_back(false);
                emit(p,result.untouched);
                continue;
            }
        }
        struct Fragment { Face face; Polygon projection; };
        std::vector<Fragment> pending;
        if (!projectedSource.empty()) pending.push_back({std::move(p),std::move(projectedSource)});
        for (auto const& cached:masks) {
            auto const& mask=*cached.polygon;
            std::vector<Fragment> next; next.reserve(pending.size()+4);
            for (auto& fragment:pending) {
                auto const& f=fragment.face;
                auto const& fp=fragment.projection;
                if (fp.empty()) { next.push_back(std::move(fragment)); continue; }
                auto lo=fp.front(),hi=lo;
                for (auto v:fp) { lo=glm::min(lo,v); hi=glm::max(hi,v); }
                if (!(lo.x<cached.hi.x && cached.lo.x<hi.x && lo.y<cached.hi.y && cached.lo.y<hi.y)) {
                    next.push_back(std::move(fragment)); continue;
                }
                // Convex half-plane certificates avoid rebuilding a polygon
                // intersection for the overwhelmingly common inside/outside case.
                bool covered=cached.certified,separated=false;
                if (cached.certified) for (auto l:cached.edges) {
                    bool allOutside=true;
                    for (auto v:fp) {
                        double d=glm::dot(l,glm::dvec3(v,1));
                        covered&=d>=0; allOutside&=d<0;
                    }
                    if (allOutside) { separated=true; break; }
                }
                if (separated || (!covered && intersect(fp,mask).empty())) { next.push_back(std::move(fragment)); continue; }
                affected=true;
                if (covered) continue;
                auto inside=f;
                for (size_t e=0;e<mask.size() && !inside.empty();++e) {
                    auto l=cached.edges[e];
                    auto outside=edge(inside,l,false);
                    auto projection=projected(outside);
                    if (!projection.empty()) next.push_back({std::move(outside),std::move(projection)});
                    inside=edge(inside,l,true);
                }
            }
            pending=std::move(next);
            if (pending.empty()) break;
        }
        affected|=pending.empty();
        result.affected.push_back(affected);
        if (affected) ++result.stats.intersecting;
        auto& output=affected ? result.clipped : result.untouched;
        for (auto const& f:pending) emit(f.face,output);
    }
    result.stats.output=(result.untouched.size()+result.clipped.size())/4;
    return result;
}
Cut clipInside(std::span<Vertex const> quads, glm::mat4 const& m, Window const& window) {
    Cut result;
    auto masks = prepareMasks(window, &line, &clean, &area);
    if (masks.empty()) {
        for (size_t q = 0; q + 4 <= quads.size(); q += 4) {
            result.stats.triangles += 2;
            result.affected.push_back(false);
            result.affected.push_back(false);
        }
        return result;
    }
    for (size_t q = 0; q + 4 <= quads.size(); q += 4) for (auto indices : {std::array<size_t, 3>{0, 1, 2}, {0, 2, 3}}) {
        ++result.stats.triangles;
        std::array<Vertex, 3> triangle{quads[q + indices[0]], quads[q + indices[1]], quads[q + indices[2]]};
        auto p = near(face(triangle, m));
        auto projectedSource = projected(p);
        if (projectedSource.empty()) {
            result.affected.push_back(false);
            continue;
        }
        struct Fragment { Face face; Polygon projection; };
        std::vector<Fragment> remaining{{std::move(p), std::move(projectedSource)}};
        size_t const beforeVertices = result.clipped.size();
        for (auto const& cached : masks) {
            auto const& mask = *cached.polygon;
            std::vector<Fragment> nextRemaining;
            nextRemaining.reserve(remaining.size() + 2);
            for (auto& fragment : remaining) {
                auto const& f = fragment.face;
                auto const& fp = fragment.projection;
                if (fp.empty()) continue;
                auto lo = fp.front(), hi = lo;
                for (auto v : fp) { lo = glm::min(lo, v); hi = glm::max(hi, v); }
                if (!(lo.x < cached.hi.x && cached.lo.x < hi.x && lo.y < cached.hi.y && cached.lo.y < hi.y)) {
                    nextRemaining.push_back(std::move(fragment));
                    continue;
                }
                bool covered = cached.certified, separated = false;
                if (cached.certified) for (auto l : cached.edges) {
                    bool allOutside = true;
                    for (auto v : fp) {
                        double d = glm::dot(l, glm::dvec3(v, 1));
                        covered &= d >= 0;
                        allOutside &= d < 0;
                    }
                    if (allOutside) { separated = true; break; }
                }
                if (separated || (!covered && intersect(fp, mask).empty())) {
                    nextRemaining.push_back(std::move(fragment));
                    continue;
                }
                if (covered) {
                    emit(f, result.clipped);
                    continue;
                }
                auto inside = f;
                for (size_t e = 0; e < mask.size() && !inside.empty(); ++e) {
                    auto l = cached.edges[e];
                    auto outside = edge(inside, l, false);
                    auto outsideProj = projected(outside);
                    if (!outsideProj.empty()) nextRemaining.push_back({std::move(outside), std::move(outsideProj)});
                    inside = edge(inside, l, true);
                }
                if (!projected(inside).empty()) emit(inside, result.clipped);
            }
            remaining = std::move(nextRemaining);
            if (remaining.empty()) break;
        }
        bool const emitted = result.clipped.size() > beforeVertices;
        result.affected.push_back(emitted);
        if (emitted) ++result.stats.intersecting;
    }
    result.stats.output = result.clipped.size() / 4;
    return result;
}
bool disjoint(std::span<Vertex const> vertices,glm::mat4 const& matrix,Window const& window) {
    if (vertices.empty()) return true;
    glm::dvec2 lo(std::numeric_limits<double>::infinity()),hi(-std::numeric_limits<double>::infinity());
    for (auto const& v:vertices) {
        auto c=glm::dmat4(matrix)*glm::dvec4(v.pos,1);
        for (int i=0;i<4;++i) if (!std::isfinite(c[i])) return false;
        if (c.w<=1e-6 || c.z<0 || c.z>c.w) return false;
        auto p=glm::dvec2(c)/c.w; lo=glm::min(lo,p); hi=glm::max(hi,p);
    }
    for (auto const& mask:window) {
        if (mask.empty()) continue;
        glm::dvec2 ml=mask[0],mh=ml;
        for (auto p:mask) { ml=glm::min(ml,p); mh=glm::max(mh,p); }
        if (lo.x<mh.x && ml.x<hi.x && lo.y<mh.y && ml.y<hi.y) return false;
    }
    return true;
}
void Batch::append(size_t group,std::span<Vertex const> source,glm::vec3 origin) {
    if (source.empty()) return;
    size_t first=vertices.size();
    vertices.reserve(first+source.size());
    for (auto v:source) { v.pos-=origin; vertices.push_back(v); }
    if (!ranges.empty() && ranges.back().group==group && ranges.back().origin==origin)
        ranges.back().count+=source.size();
    else ranges.push_back({group,first,source.size(),origin});
}
bool reusable(Batch const& a,Batch const& b) {
    if (a.ranges!=b.ranges || a.vertices.size()!=b.vertices.size()) return false;
    for (size_t i=0;i<a.vertices.size();++i) {
        auto const& x=a.vertices[i]; auto const& y=b.vertices[i];
        if (x.pos!=y.pos || x.uv!=y.uv || x.normal!=y.normal) return false;
    }
    return true;
}
std::optional<ParsedOcular> parseOcularBoneName(std::string_view name) {
    bool isScope = false;
    std::string_view rest;
    if (name.starts_with("ocular_scope")) {
        isScope = true;
        rest = name.substr(std::string_view("ocular_scope").size());
    } else if (name.starts_with("ocular_sight")) {
        rest = name.substr(std::string_view("ocular_sight").size());
    } else if (name.starts_with("ocular")) {
        rest = name.substr(std::string_view("ocular").size());
    } else {
        return std::nullopt;
    }
    if (rest.empty()) return ParsedOcular{1, isScope};
    if (!rest.starts_with('_')) return std::nullopt;
    int num = 0;
    if (!parsePositiveIndexSuffix(rest.substr(1), num)) return std::nullopt;
    return ParsedOcular{num, isScope};
}

std::optional<int> parseDivisionBoneName(std::string_view name) {
    if (!name.starts_with("division")) return std::nullopt;
    auto rest = name.substr(std::string_view("division").size());
    if (rest.empty()) return 0;
    if (!rest.starts_with('_')) return std::nullopt;
    int num = 0;
    if (!parsePositiveIndexSuffix(rest.substr(1), num) || num <= 0) return std::nullopt;
    return num - 1;
}

std::vector<OcularEntry> collectOculars(GeoModel const& model) {
    std::vector<OcularEntry> out;
    for (int i = 0; i < static_cast<int>(model.bones.size()); ++i) {
        if (auto parsed = parseOcularBoneName(model.bones[i].name)) {
            out.push_back({i, parsed->order, 0, parsed->isScopeOcular});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](OcularEntry const& a, OcularEntry const& b) {
        return a.order < b.order;
    });
    for (int slot = 0; slot < static_cast<int>(out.size()); ++slot) {
        out[slot].slot = slot;
    }
    return out;
}

std::optional<int> ocularSlot(GeoModel const& model, std::vector<OcularEntry> const& oculars, int bone) {
    for (int i = bone; i >= 0; i = model.bones[i].parent) {
        for (auto const& entry : oculars) {
            if (entry.bone == i) return entry.slot;
        }
    }
    return std::nullopt;
}

std::optional<int> divisionSlot(GeoModel const& model, int bone) {
    for (int i = bone; i >= 0; i = model.bones[i].parent) {
        if (auto slot = parseDivisionBoneName(model.bones[i].name)) return slot;
    }
    return std::nullopt;
}

bool isIlluminatedBone(GeoModel const& model, int bone) {
    auto containsIlluminated = [](std::string_view s) {
        constexpr std::string_view target = "illuminated";
        if (s.size() < target.size()) return false;
        for (size_t i = 0; i + target.size() <= s.size(); ++i) {
            bool match = true;
            for (size_t k = 0; k < target.size(); ++k) {
                char c = s[i + k];
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                if (c != target[k]) { match = false; break; }
            }
            if (match) return true;
        }
        return false;
    };
    for (int i = bone; i >= 0; i = model.bones[i].parent) {
        if (model.bones[i].illuminated || containsIlluminated(model.bones[i].name)) return true;
    }
    return false;
}

Part part(GeoModel const& model, int bone) {
    for (int i = bone; i >= 0; i = model.bones[i].parent) {
        auto const& n = model.bones[i].name;
        if (n.starts_with("scope_view") || n.starts_with("laser_beam")) return Part::Hidden;
    }
    for (int i = bone; i >= 0; i = model.bones[i].parent) {
        auto const& n = model.bones[i].name;
        if (n == "ocular_ring") return Part::Ring;
        if (parseOcularBoneName(n).has_value()) return Part::Ocular;
        if (parseDivisionBoneName(n).has_value()) return Part::Division;
        if (n == "scope_body") return Part::Body;
    }
    return Part::Physical;
}
Visit acogVisibility(Bone const& b,Bone const*) {
    auto n=std::string_view(b.name);
    return n.starts_with("scope_view") || n.starts_with("laser_beam") ? Visit::Hide : Visit::Draw;
}
int scopeViewBoneForIndex(GeoModel const& attachment, int desired1Based) {
    int const desired = std::max(1, desired1Based);
    if (desired > 1) {
        if (int idx = attachment.find("scope_view_" + std::to_string(desired)); idx >= 0) return idx;
    }
    if (int idx = attachment.find("scope_view"); idx >= 0) return idx;
    if (int idx = attachment.find("scope_view_2"); idx >= 0) return idx;
    return -1;
}
int scopeViewBone(GeoModel const& attachment, std::optional<std::vector<int>> const& views, int zoomNumber) {
    int desired = 1;
    if (views && !views->empty()) {
        int const safeZoom = zoomNumber >= 0 ? zoomNumber : 0;
        desired = std::max(1, (*views)[static_cast<size_t>(safeZoom) % views->size()]);
    }
    return scopeViewBoneForIndex(attachment, desired);
}
glm::mat4 aimInverseForView(GeoModel const& gun, GeoModel const& attachment,
    std::optional<std::array<float, 3>> const& mountOffset, int desired1Based) {
    // positioningInverse handles each independent root's 24-pixel offset.
    int const viewBone = scopeViewBoneForIndex(attachment, desired1Based);
    return glm::translate(positioningInverse(attachment, attachment.path(viewBone)),
        -attachmentMountOffset(mountOffset))
        * positioningInverse(gun, gun.path(gun.find("scope_pos")));
}
glm::mat4 aimInverse(GeoModel const& gun,GeoModel const& attachment,std::optional<std::array<float, 3>> const& mountOffset,
    std::optional<std::vector<int>> const& views, int zoomNumber) {
    int const viewBone = scopeViewBone(attachment, views, zoomNumber);
    return glm::translate(positioningInverse(attachment,attachment.path(viewBone)),
        -attachmentMountOffset(mountOffset))
        *positioningInverse(gun,gun.path(gun.find("scope_pos")));
}
} // namespace tacz::model::scope
