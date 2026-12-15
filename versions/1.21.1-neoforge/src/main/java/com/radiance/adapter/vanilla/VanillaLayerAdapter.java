package com.radiance.adapter.vanilla;

import com.radiance.api.render.SourceHooks;
import com.radiance.mixin_related.SourceCompatibility;
import com.radiance.render.contract.TakeoverSubmission.*;
import java.util.ArrayList;
import java.util.List;
import net.minecraft.client.renderer.entity.EnderDragonRenderer;
import net.minecraft.client.renderer.entity.EntityRenderer;
import net.minecraft.client.renderer.entity.LivingEntityRenderer;
import net.minecraft.client.renderer.entity.layers.*;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.LivingEntity;

/** Ordered descriptors of actual vanilla layer capabilities; all callbacks still execute. */
public final class VanillaLayerAdapter {
    private VanillaLayerAdapter() {}

    public record Description(
            LayerPlan layers, boolean compatible, boolean hasIndependentLayers, List<?> inputs) {}

    private static final Description EMPTY = describeLayers(List.of(), false, false);
    private static final Description DRAGON = describeLayers(List.of(), false, true);

    private static final Object SOURCE_LAYERS = new Object();
    private static final ClassValue<Boolean> INDEPENDENT_LAYERS =
            new ClassValue<>() {
                @Override
                protected Boolean computeValue(Class<?> layer) {
                    return SourceHooks.independentLivingLayer(layer);
                }
            };

    private static final class SourcePlan {
        boolean armor, dragon;
        Description value;

        boolean matches(List<?> actual, boolean armor, boolean dragon) {
            if (value == null || this.armor != armor || this.dragon != dragon) return false;
            var inputs = value.inputs();
            if (inputs.size() != actual.size()) return false;
            for (int i = 0; i < inputs.size(); i++)
                if (inputs.get(i) != actual.get(i)) return false;
            return true;
        }
    }

    public static Description describeSource(Entity owner, EntityRenderer<?> renderer) {
        boolean dragon = renderer instanceof EnderDragonRenderer;
        if (!(renderer instanceof LivingEntityRenderer<?, ?> living))
            return dragon ? DRAGON : EMPTY;
        var layers =
                ((com.radiance.mixins.vulkan_render_integration.accessor
                                        .LivingRendererLayersAccessor)
                                living)
                        .radiance$getLayers();
        boolean armor =
                owner instanceof LivingEntity equipped
                        && VanillaEmissionAdapter.hasRenderedArmor(equipped::getItemBySlot);
        if (!(owner instanceof com.radiance.client.vertex.SourceBindings.Owner source))
            return describeLayers(List.copyOf(layers), armor, dragon);
        var memo = source.radiance$bindings().definition(SOURCE_LAYERS, SourcePlan::new);
        if (!memo.matches(layers, armor, dragon)) {
            memo.armor = armor;
            memo.dragon = dragon;
            memo.value = describeLayers(List.copyOf(layers), armor, dragon);
            com.radiance.api.audit.RenderAuditBridge.counter(
                    "SOURCE", "LAYER_PLAN_PREPARED", 1, "");
        } else
            com.radiance.api.audit.RenderAuditBridge.counter("SOURCE", "LAYER_PLAN_REUSED", 1, "");
        return memo.value;
    }

    private static boolean independent(Object layer) {
        return INDEPENDENT_LAYERS.get(layer.getClass());
    }

    private static Description describeLayers(List<?> layers, boolean armor, boolean dragon) {
        boolean compatible = true, independent = false;
        for (var layer : layers) {
            if (independent(layer)) independent = true;
            else compatible &= SourceCompatibility.producer(layer.getClass());
        }
        return new Description(describe(layers, armor, dragon), compatible, independent, layers);
    }

    public static LayerPlan describe(Iterable<?> layers, boolean armorActive, boolean dragon) {
        var result = new ArrayList<Layer>();
        int order = 0;
        if (dragon) result.add(new Layer(order++, LayerKind.EYES, Composition.EYE_OWNER));
        for (var layer : layers) {
            LayerKind kind = LayerKind.DECORATION;
            Composition composition = Composition.SOURCE_ORDER;
            if (layer instanceof EyesLayer<?, ?>) {
                kind = LayerKind.EYES;
                composition = Composition.EYE_OWNER;
            } else if (layer instanceof WardenEmissiveLayer<?, ?>
                    || layer instanceof BreezeEyesLayer
                    || layer instanceof CatCollarLayer
                    || layer instanceof WolfCollarLayer
                    || layer instanceof IronGolemCrackinessLayer
                    || layer instanceof HorseMarkingLayer
                    || (armorActive && layer instanceof HumanoidArmorLayer<?, ?, ?>)) {
                kind = LayerKind.SURFACE_COATING;
                composition = Composition.SURFACE_OWNER;
            } else if (layer instanceof EnergySwirlLayer<?, ?>) kind = LayerKind.ENERGY;
            result.add(new Layer(order++, kind, composition));
        }
        return new LayerPlan(result);
    }
}
