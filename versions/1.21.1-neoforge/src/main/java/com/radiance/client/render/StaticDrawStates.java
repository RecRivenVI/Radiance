package com.radiance.client.render;

import com.mojang.blaze3d.systems.RenderSystem;
import com.radiance.render.contract.DrawStateSnapshot;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.client.renderer.Sheets;

/** Face and material state from reviewed standard drawing layers. */
public final class StaticDrawStates {
    /** Set by reviewed vanilla factories, not inferred from a RenderType name or texture. */
    public interface SourceAccess {
        void radiance$declareState(DrawStateSnapshot.UvTransform uv);

        DrawStateSnapshot.UvTransform radiance$declaredState();
    }

    public static void declare(RenderType layer, DrawStateSnapshot.UvTransform uv) {
        ((SourceAccess) layer).radiance$declareState(uv);
    }

    private StaticDrawStates() {}

    public static RenderType painting(RenderType layer) {
        declare(layer, DrawStateSnapshot.UvTransform.IDENTITY);
        return layer;
    }

    public static DrawStateSnapshot capture(RenderType layer) {
        if (!(layer instanceof RenderType.CompositeRenderType composite)
                || layer.getClass() != RenderType.CompositeRenderType.class
                || !(layer instanceof SourceAccess declaredSource)) return null;
        var declared = declaredSource.radiance$declaredState();
        if (declared == null
                && layer != Sheets.solidBlockSheet()
                && layer != Sheets.cutoutBlockSheet()
                && layer != Sheets.translucentItemSheet()
                && layer != Sheets.translucentCullBlockSheet()) return null;
        if (!com.radiance.mixin_related.SourceCompatibility.compatible(
                        com.radiance.mixin_related.SourceCompatibility.Source.STATIC_STATE)
                || !com.radiance.api.render.SourceHooks.supportsStaticState(layer)) return null;
        RenderSystem.assertOnRenderThread();
        // CULL's setup is a no-op (only NO_CULL changes the enable). Cull enable/mode,
        // winding and shader colour are inherited globals and must still be sampled now.
        var colour = RenderSystem.getShaderColor();
        int faces = MaterialFaces.current();
        if (composite.state.cullState == net.minecraft.client.renderer.RenderStateShard.NO_CULL)
            faces = MaterialFaces.withEnabled(false);
        else if (composite.state.cullState != net.minecraft.client.renderer.RenderStateShard.CULL)
            return null;
        return new DrawStateSnapshot(
                faces,
                RenderSystem.getShaderLineWidth(),
                colour[0],
                colour[1],
                colour[2],
                colour[3],
                declared == null ? DrawStateSnapshot.UvTransform.IDENTITY : declared);
    }
}
