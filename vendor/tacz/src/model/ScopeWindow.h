#pragma once
#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include "model/GeoModel.h"

namespace tacz::model::scope {
// Convex CCW polygons in NDC; a Window is their union, never a bounding circle.
using Polygon = std::vector<glm::dvec2>;
using Window = std::vector<Polygon>;
struct Stats { size_t triangles=0, intersecting=0, output=0; };
struct Cut {
    std::vector<Vertex> untouched, clipped; // quads; triangles repeat their last vertex
    std::vector<uint8_t> affected;
    Stats stats;
};
Polygon intersect(Polygon subject, Polygon const& convex);
Window difference(Polygon subject, Polygon const& convex);
Window projectQuads(std::span<Vertex const>, glm::mat4 const& clipFromLocal);
Polygon eyeBox(glm::vec3 ocularViewOrigin, glm::mat4 const& clipFromView, float progress);
Window intersect(Window const&, Polygon const& convex);
// Conservative group rejection. Near/w crossings always require triangle clipping.
bool disjoint(std::span<Vertex const>, glm::mat4 const&, Window const&);
// Positive-w and D3D [0,w] near/far clipping precede perspective division.
// Intersections interpolate local attributes with the homogeneous edge parameter.
Cut subtract(std::span<Vertex const> quads, glm::mat4 const& clipFromLocal, Window const&);
// Keep only geometry falling INSIDE the convex polygon union mask (for optical divisions/reticles).
Cut clipInside(std::span<Vertex const> quads, glm::mat4 const& clipFromLocal, Window const&);
// One upload can contain independent draw ranges. Keep each range's original
// bone-local coordinates and origin: no baking/quantization of animated matrices.
struct Range {
    size_t group=0,first=0,count=0;
    glm::vec3 origin{0};
    bool operator==(Range const&) const = default;
};
struct Batch {
    std::vector<Vertex> vertices;
    std::vector<Range> ranges;
    void append(size_t group,std::span<Vertex const>,glm::vec3 origin);
};
// Zero tolerance. Even subpixel changes rebuild; no stale window can leak pixels.
bool reusable(Batch const&,Batch const&);
enum class Part { Physical, Body, Ocular, Division, Ring, Hidden };
struct ParsedOcular {
    int order = 1;
    bool isScopeOcular = false;
};
struct OcularEntry {
    int bone = -1;
    int order = 1;
    int slot = 0;
    bool isScopeOcular = false;
};
std::optional<ParsedOcular> parseOcularBoneName(std::string_view name);
std::optional<int> parseDivisionBoneName(std::string_view name); // 0-based: division->0, division_2->1
std::vector<OcularEntry> collectOculars(GeoModel const& model);
std::optional<int> ocularSlot(GeoModel const& model, std::vector<OcularEntry> const& oculars, int bone);
std::optional<int> divisionSlot(GeoModel const& model, int bone);
bool isIlluminatedBone(GeoModel const& model, int bone);
Part part(GeoModel const&, int bone);
Visit acogVisibility(Bone const&, Bone const*);
int scopeViewBoneForIndex(GeoModel const& attachment, int desired1Based = 1);
int scopeViewBone(GeoModel const& attachment, std::optional<std::vector<int>> const& views = std::nullopt, int zoomNumber = 0);
glm::mat4 aimInverseForView(GeoModel const& gun, GeoModel const& attachment,
    std::optional<std::array<float, 3>> const& mountOffset = std::nullopt,
    int desired1Based = 1);
glm::mat4 aimInverse(GeoModel const& gun, GeoModel const& attachment,
    std::optional<std::array<float, 3>> const& mountOffset = std::nullopt,
    std::optional<std::vector<int>> const& views = std::nullopt,
    int zoomNumber = 0);
} // namespace tacz::model::scope
