package com.radiance.adapter.vanilla;

import com.mojang.blaze3d.vertex.PoseStack;
import com.radiance.api.render.RenderSpace;
import com.radiance.client.vertex.*;
import com.radiance.mixin_related.SourceCompatibility;
import net.minecraft.client.Minecraft;
import net.minecraft.client.renderer.*;
import net.minecraft.client.renderer.blockentity.BeaconRenderer;
import net.minecraft.client.renderer.blockentity.BedRenderer;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderDispatcher;
import net.minecraft.client.renderer.blockentity.BlockEntityRenderer;
import net.minecraft.client.renderer.blockentity.ChestRenderer;
import net.minecraft.client.renderer.blockentity.SignRenderer;
import net.minecraft.client.renderer.texture.OverlayTexture;
import net.minecraft.world.level.block.AbstractChestBlock;
import net.minecraft.world.level.block.ChestBlock;
import net.minecraft.world.level.block.entity.BedBlockEntity;
import net.minecraft.world.level.block.entity.BlockEntity;
import net.minecraft.world.level.block.entity.LidBlockEntity;
import net.minecraft.world.level.block.entity.SignBlockEntity;
import net.minecraft.world.level.block.entity.SignText;
import net.minecraft.world.phys.Vec3;

/** World-only dispatch; GUI item/preview renderers keep their original execution. */
public final class VanillaBlockReplacement {
    private static final ThreadLocal<BlockEntity> WORLD_FALLBACK = new ThreadLocal<>();
    private static final ClassValue<Boolean> DISTANCE_ONLY =
            new ClassValue<>() {
                @Override
                protected Boolean computeValue(Class<?> type) {
                    try {
                        return type.getMethod("shouldRender", BlockEntity.class, Vec3.class)
                                        .getDeclaringClass()
                                == BlockEntityRenderer.class;
                    } catch (NoSuchMethodException e) {
                        throw new IllegalStateException(
                                "Missing block entity renderer contract", e);
                    }
                }
            };

    private VanillaBlockReplacement() {}

    public interface SignOutline {
        boolean radiance$outlined(SignBlockEntity sign, SignText text);
    }

    private record SignInputs(
            SignText front,
            SignText back,
            boolean filtered,
            boolean frontOutline,
            boolean backOutline,
            long atlas) {}

    public static boolean eligible(BlockEntityRenderer<?> renderer) {
        return PartModelCapture.ENABLED
                && renderer != null
                && PartModelCapture.sourceCompatible()
                && SourceCompatibility.producer(renderer.getClass())
                && SourceCompatibility.compatible(SourceCompatibility.Source.STATIC_STATE);
    }

    private record Inputs(
            Object renderer,
            Object state,
            Object content,
            RenderSpace space,
            Object origin,
            boolean restable)
            implements com.radiance.api.render.BlockEntityPublications.StableInputs {}

    public static Object stableInputs(
            BlockEntityRenderer<?> renderer,
            BlockEntity entity,
            float partial,
            RenderSpace.Placement placement) {
        if (!eligible(renderer) || !valid(entity) || !distanceOnly(renderer)) return null;
        // Retain only blocks with explicit invalidation. All other renderers run every visible
        // frame.
        Object content;
        boolean restable = true;
        if (entity instanceof BedBlockEntity bed && renderer instanceof BedRenderer) {
            content = bed.getColor();
        } else if (entity instanceof SignBlockEntity sign
                && renderer instanceof SignRenderer
                && renderer instanceof SignOutline style) {
            var front = sign.getFrontText();
            var back = sign.getBackText();
            content =
                    new SignInputs(
                            front,
                            back,
                            Minecraft.getInstance().isTextFilteringEnabled(),
                            style.radiance$outlined(sign, front),
                            style.radiance$outlined(sign, back),
                            com.radiance.client.texture.FontAtlasLifecycle.revision());
            // Outlines depend on camera distance, even with immutable text.
            restable = !front.hasGlowingText() && !back.hasGlowingText();
        } else if (entity instanceof LidBlockEntity chest
                && renderer instanceof ChestRenderer<?>
                && entity.getBlockState().getBlock() instanceof AbstractChestBlock<?> block) {
            var openness =
                    block.combine(
                                    entity.getBlockState(),
                                    entity.getLevel(),
                                    entity.getBlockPos(),
                                    true)
                            .apply(ChestBlock.opennessCombiner(chest));
            float previous = openness.get(0);
            if (previous != openness.get(1)) return null;
            content = previous;
        } else return null;
        return new Inputs(
                renderer,
                entity.getBlockState(),
                content,
                placement == null ? null : placement.space(),
                placement == null ? null : placement.origin(),
                restable);
    }

    public static boolean distanceOnly(BlockEntityRenderer<?> renderer) {
        return DISTANCE_ONLY.get(renderer.getClass())
                || renderer.getClass() == BeaconRenderer.class
                        && SourceCompatibility.producer(BeaconRenderer.class);
    }

    public static boolean valid(BlockEntity entity) {
        return !entity.isRemoved()
                && entity.hasLevel()
                && entity.getType().isValid(entity.getBlockState());
    }

    public static void renderWorldFallback(
            BlockEntityRenderDispatcher dispatcher,
            BlockEntity entity,
            float partial,
            PoseStack pose,
            MultiBufferSource buffers) {
        var parent = WORLD_FALLBACK.get();
        WORLD_FALLBACK.set(entity);
        try {
            dispatcher.render(entity, partial, pose, buffers);
        } finally {
            if (parent == null) WORLD_FALLBACK.remove();
            else WORLD_FALLBACK.set(parent);
        }
    }

    public static boolean bypassFallbackDistance(
            BlockEntityRenderer<?> renderer, BlockEntity entity) {
        return WORLD_FALLBACK.get() == entity && distanceOnly(renderer);
    }

    public static void render(
            BlockEntity entity,
            float partial,
            PoseStack pose,
            StorageVertexConsumerProvider buffers) {
        render(
                entity,
                partial,
                pose,
                buffers,
                Minecraft.getInstance().getBlockEntityRenderDispatcher().camera.getPosition());
    }

    public static void render(
            BlockEntity entity,
            float partial,
            PoseStack pose,
            StorageVertexConsumerProvider buffers,
            net.minecraft.world.phys.Vec3 cameraPosition) {
        var renderer = Minecraft.getInstance().getBlockEntityRenderDispatcher().getRenderer(entity);
        if (!valid(entity)
                || !distanceOnly(renderer) && !renderer.shouldRender(entity, cameraPosition))
            return;
        buffers.declaredParts(System.identityHashCode(entity), renderer.getClass().getName());
        buffers.sourceOwner = entity;
        capture(
                renderer,
                entity,
                partial,
                pose,
                buffers,
                LevelRenderer.getLightColor(entity.getLevel(), entity.getBlockPos()),
                OverlayTexture.NO_OVERLAY);
    }

    @SuppressWarnings("unchecked")
    public static void capture(
            BlockEntityRenderer<?> renderer,
            BlockEntity entity,
            float partial,
            PoseStack pose,
            StorageVertexConsumerProvider buffers,
            int light,
            int overlay) {
        BoundPartCapture.collect(
                buffers,
                null,
                () ->
                        ((BlockEntityRenderer<BlockEntity>) renderer)
                                .render(entity, partial, pose, buffers, light, overlay));
    }
}
