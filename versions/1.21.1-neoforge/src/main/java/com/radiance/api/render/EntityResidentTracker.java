package com.radiance.api.render;

import com.radiance.api.audit.RenderAuditBridge;
import com.radiance.client.vertex.RigidModelCapture;
import com.radiance.mixin_related.SourceCompatibility;
import java.util.ArrayList;
import java.util.List;
import net.minecraft.client.Minecraft;
import net.minecraft.client.renderer.block.model.ItemOverrides;
import net.minecraft.client.renderer.entity.EntityRenderer;
import net.minecraft.core.component.DataComponentPatch;
import net.minecraft.world.entity.Display;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.decoration.ArmorStand;
import net.minecraft.world.entity.decoration.ItemFrame;
import net.minecraft.world.entity.decoration.Painting;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.neoforged.bus.EventBus;
import net.neoforged.bus.ListenerList;
import net.neoforged.neoforge.client.event.RenderItemInFrameEvent;
import net.neoforged.neoforge.client.event.RenderLivingEvent;
import net.neoforged.neoforge.client.event.RenderNameTagEvent;
import net.neoforged.neoforge.client.extensions.common.IClientItemExtensions;
import net.neoforged.neoforge.common.NeoForge;

/** Reuses complete, accepted rigid publications for stable Vanilla entity appearances. */
public final class EntityResidentTracker {
    public interface Source {
        Entry radiance$residentEntity();

        void radiance$residentEntity(Entry entry);
    }

    // The retained PT body has no lightmap inputs. Live callbacks sample light separately.
    public record Inputs(
            Class<?> renderer,
            double x,
            double y,
            double z,
            float yaw,
            float pitch,
            Object appearance) {}

    public static final class Entry {
        private final Inputs inputs;
        private final long[] identities;
        private final int confirmations;
        private final long generation;

        private Entry(Inputs inputs, long[] identities, int confirmations, long generation) {
            this.inputs = inputs;
            this.identities = identities;
            this.confirmations = confirmations;
            this.generation = generation;
        }
    }

    private record Observation(Source source, Inputs inputs, int first, int end) {}

    private record Selection(Entity source, long[] identities) {}

    private record Stack(Item item, int count, DataComponentPatch components) {}

    private static final int REST_FRAMES = 3;
    private final long generation;
    private final List<Observation> observations = new ArrayList<>();
    private final List<Selection> selections = new ArrayList<>();

    public EntityResidentTracker() {
        var frame = WorldScene.submissionFrame();
        generation = frame == null ? -1 : frame.resourceGeneration();
    }

    // Listener lists stay live across registration/removal. Only callbacks that can
    // replace or cancel a body disqualify that kind of body from reuse.
    private static final ListenerList NAMES = listeners(RenderNameTagEvent.class);
    private static final ListenerList ITEMS = listeners(RenderItemInFrameEvent.class);
    private static final ListenerList PRE = listeners(RenderLivingEvent.Pre.class);
    private static final ListenerList POST = listeners(RenderLivingEvent.Post.class);

    private static ListenerList listeners(Class<?> type) {
        try {
            if (!(NeoForge.EVENT_BUS instanceof EventBus bus)) return null;
            var method = EventBus.class.getDeclaredMethod("getListenerList", Class.class);
            if (!method.trySetAccessible()) return null;
            return (ListenerList) method.invoke(bus, type);
        } catch (ReflectiveOperationException | RuntimeException ignored) {
            return null;
        }
    }

    private static boolean active(ListenerList list) {
        return list == null || list.getListeners().length != 0;
    }

    public boolean liveNames() {
        return active(NAMES);
    }

    public static boolean moving(Entity entity) {
        return entity.xOld != entity.getX()
                || entity.yOld != entity.getY()
                || entity.zOld != entity.getZ()
                || entity.yRotO != entity.getYRot()
                || entity.xRotO != entity.getXRot();
    }

    public Inputs describe(
            Minecraft client,
            Entity entity,
            EntityRenderer<?> renderer,
            com.radiance.adapter.vanilla.VanillaLayerAdapter.Description layers,
            float partial) {
        if (generation < 0
                || !(entity instanceof Source)
                || entity.isRemoved()
                || entity.hasCustomName()
                || entity.isCustomNameVisible()
                || entity.isInvisible()
                || entity.displayFireAnimation()
                || entity.isFullyFrozen()
                || entity.isPassenger()
                || entity.isVehicle()
                || !renderer.getClass()
                        .getName()
                        .startsWith("net.minecraft.client.renderer.entity.")
                || !SourceCompatibility.producer(renderer.getClass())
                || moving(entity)) return null;

        Object appearance;
        if (entity.getClass() == Painting.class) {
            var painting = (Painting) entity;
            appearance = List.of(painting.getVariant(), painting.getDirection());
        } else if (entity.getClass() == ItemFrame.class
                || entity.getClass() == net.minecraft.world.entity.decoration.GlowItemFrame.class) {
            var frame = (ItemFrame) entity;
            if (!frame.getItem().isEmpty() && active(ITEMS)
                    || frame.getItem().has(net.minecraft.core.component.DataComponents.MAP_ID))
                return null;
            var item = staticItem(client, frame.getItem());
            if (item == null) return null;
            appearance = List.of(frame.getDirection(), frame.getRotation(), item);
        } else if (entity.getClass() == ArmorStand.class) {
            var stand = (ArmorStand) entity;
            // The layer list can change while the entity and equipment stay identical.
            if (!(renderer
                            instanceof
                            net.minecraft.client.renderer.entity.ArmorStandRenderer actual)
                    || !layers.compatible()
                    || layers.hasIndependentLayers()
                    || !SourceCompatibility.producer(actual.getModel().getClass())
                    || active(PRE)
                    || active(POST)
                    || stand.level().getGameTime() - stand.lastHit < 5
                    || stand.hurtTime != 0
                    || stand.deathTime != 0
                    || stand.yBodyRot != stand.yBodyRotO
                    || stand.yHeadRot != stand.yHeadRotO) return null;
            var content = new ArrayList<>();
            content.add(actual.getModel());
            content.add(layers.inputs());
            content.add(stand.isSmall());
            content.add(stand.isShowArms());
            content.add(stand.isNoBasePlate());
            content.add(stand.isMarker());
            content.add(stand.yBodyRot);
            content.add(stand.yHeadRot);
            content.addAll(
                    List.of(
                            stand.getHeadPose(),
                            stand.getBodyPose(),
                            stand.getLeftArmPose(),
                            stand.getRightArmPose(),
                            stand.getLeftLegPose(),
                            stand.getRightLegPose()));
            for (var slot : net.minecraft.world.entity.EquipmentSlot.values()) {
                var item = staticItem(client, stand.getItemBySlot(slot));
                if (item == null) return null;
                content.add(item);
            }
            appearance = List.copyOf(content);
        } else if (entity instanceof Display display) {
            var state = display.renderState();
            if (state == null
                    || state.billboardConstraints() != Display.BillboardConstraints.FIXED
                    || display.calculateInterpolationProgress(partial) < 1f) return null;
            switch (display) {
                case Display.BlockDisplay block when block.blockRenderState() != null ->
                        appearance = List.of(state, block.blockRenderState());
                case Display.ItemDisplay item when item.itemRenderState() != null -> {
                    var itemState = item.itemRenderState();
                    var stack = staticItem(client, itemState.itemStack());
                    if (stack == null) return null;
                    appearance = List.of(state, itemState.itemTransform(), stack);
                }
                // This source draws its name into the text display's own split output.
                case Display.TextDisplay text when !liveNames() && text.textRenderState() != null ->
                        appearance = List.of(state, text.textRenderState());
                default -> {
                    return null;
                }
            }
        } else return null;

        return new Inputs(
                renderer.getClass(),
                entity.getX(),
                entity.getY(),
                entity.getZ(),
                entity.getYRot(),
                entity.getXRot(),
                appearance);
    }

    private static Stack staticItem(Minecraft client, ItemStack stack) {
        if (!stack.isEmpty()) {
            var model = client.getItemRenderer().getItemModelShaper().getItemModel(stack);
            if (model.isCustomRenderer()
                    || model.getOverrides() != ItemOverrides.EMPTY
                    || IClientItemExtensions.of(stack) != IClientItemExtensions.DEFAULT)
                return null;
        }
        return new Stack(stack.getItem(), stack.getCount(), stack.getComponentsPatch());
    }

    public boolean select(Entity entity, Inputs inputs) {
        if (inputs == null) return false;
        var source = (Source) entity;
        var entry = source.radiance$residentEntity();
        if (entry == null
                || entry.generation != generation
                || entry.confirmations < REST_FRAMES
                || !entry.inputs.equals(inputs)) return false;
        for (long id : entry.identities) if (!PersistentInstances.owns(id, entity)) return false;
        selections.add(new Selection(entity, entry.identities));
        return true;
    }

    public void observe(Entity entity, Inputs inputs, int first, int end) {
        if (!(entity instanceof Source source)) return;
        if (inputs == null || first == end) {
            source.radiance$residentEntity(null);
            return;
        }
        observations.add(new Observation(source, inputs, first, end));
    }

    public void confirm(List<RigidModelCapture.Draw> draws) {
        for (var observation : observations) {
            int count = observation.end - observation.first;
            var source = observation.source;
            var old = source.radiance$residentEntity();
            boolean same =
                    old != null
                            && old.generation == generation
                            && old.inputs.equals(observation.inputs)
                            && old.identities.length == count;
            long[] ids = new long[count];
            boolean accepted = true;
            for (int i = 0; i < count; i++) {
                var draw = draws.get(observation.first + i);
                if (!draw.resident()) {
                    accepted = false;
                    break;
                }
                ids[i] = draw.submittedIdentity();
                same &=
                        draw.reusedResident()
                                && old != null
                                && i < old.identities.length
                                && old.identities[i] == ids[i];
            }
            source.radiance$residentEntity(
                    accepted
                            ? new Entry(
                                    observation.inputs,
                                    ids,
                                    same ? old.confirmations + 1 : 0,
                                    generation)
                            : null);
        }
    }

    public void submitSelections() {
        if (selections.isEmpty()) return;
        try (var batch = new LocalModelBatch(0)) {
            for (var selection : selections)
                for (long id : selection.identities) batch.select(id, selection.source);
            batch.submit();
        }
        RenderAuditBridge.counter("SOURCE", "RESIDENT_ENTITY_REUSED", selections.size(), "");
    }
}
