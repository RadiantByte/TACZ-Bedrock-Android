#pragma once

namespace tacz::model {
// Delegate sampling/normalization/light-volume handling to the same actor setup
// used by native held items. Do not cache it with immutable gun/arm geometry:
// local light can change without a pose or skin change, and effects overwrite it.
template <typename Manager,typename Screen,typename Context,typename Player>
void setupHeldLighting(Manager& manager,Screen& screen,Context& context,Player& player) {
    manager.setupShaderParameters(screen,context,player,context.mFrameAlpha);
}

// RenderResourceKey lighting: 0=normal, 1=RTX, 2=deferred. Normal's generic
// fallback enables Lit only for entity/banner vertex materials. Vanilla held
// block materials use entity.vertex and consume the actor's TileLightColor.
// Resolve the moving-block materials lazily so accepted PBR paths keep theirs.
template <typename Renderer,typename MovingMaterials>
auto heldMaterial(Renderer& renderer,int lighting,bool blended,MovingMaterials&& moving) -> decltype(moving(blended)) {
    if (lighting==0) return &(blended ? renderer.mMatBlendBlock.get() : renderer.mMatAlphaBlock.get());
    return moving(blended);
}
} // namespace tacz::model
