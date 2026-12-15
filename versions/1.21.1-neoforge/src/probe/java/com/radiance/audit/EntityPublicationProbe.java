package com.radiance.audit;

import com.radiance.api.render.BlockEntityPublications;
import java.util.Arrays;
import java.util.Map;
import net.minecraft.client.Minecraft;
import net.minecraft.client.renderer.RenderType;
import net.minecraft.network.chat.Component;
import net.minecraft.resources.ResourceLocation;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.decoration.ArmorStand;
import net.minecraft.world.entity.decoration.ItemFrame;
import net.neoforged.neoforge.client.event.RenderItemInFrameEvent;
import net.neoforged.neoforge.client.event.RenderLivingEvent;
import net.neoforged.neoforge.client.event.RenderNameTagEvent;
import net.neoforged.neoforge.common.NeoForge;
import net.neoforged.neoforge.common.util.TriState;

/** Register actual listeners after bodies settle, then exercise cancellation separately. */
final class EntityPublicationProbe {
    private static final int WARM = 40, NAMES = 80, BODIES = 40;
    private static final int[] names = new int[3];
    private static long start, lastFrame, initialSelections;
    private static final int EFFECT = 24;
    private static int frame = -WARM - EFFECT;
    private static int items, living, post, done, missing, drawn;
    private static final Entity[] targets = new Entity[3];

    private EntityPublicationProbe() {}

    private static int index(Entity entity) {
        for (int i = 0; i < targets.length; i++) if (entity == targets[i]) return i;
        return -1;
    }

    private static void name(RenderNameTagEvent event) {
        int id = index(event.getEntity());
        if (id < 0) return;
        names[id]++;
        if (frame >= WARM + NAMES / 2) {
            event.setCanRender(TriState.FALSE);
            return;
        }
        event.setCanRender(TriState.TRUE);
        event.setContent(Component.literal("LIVE " + (id + 1)));
        if (id != 0) return;
        var pose = event.getPoseStack();
        pose.pushPose();
        try {
            pose.translate(-.25, .1, .2);
            pose.scale(.5F, .5F, .5F);
            BlockPublicationProbe.quad(
                    pose.last(),
                    event.getMultiBufferSource()
                            .getBuffer(
                                    RenderType.entitySolid(
                                            ResourceLocation.withDefaultNamespace(
                                                    "textures/block/gold_block.png"))));
            drawn++;
        } finally {
            pose.popPose();
        }
    }

    private static void item(RenderItemInFrameEvent event) {
        if (index(event.getItemFrameEntity()) == 1) {
            items++;
            event.setCanceled(true);
        }
    }

    private static void before(RenderLivingEvent.Pre<?, ?> event) {
        if (index(event.getEntity()) == 2 && ++living % 2 == 0) event.setCanceled(true);
    }

    private static void after(RenderLivingEvent.Post<?, ?> event) {
        if (index(event.getEntity()) == 2) post++;
    }

    private static long selections() {
        return RadianceAuditAdapter.sourceWork().getOrDefault("RESIDENT_ENTITY_REUSED", 0L);
    }

    static boolean poll(Minecraft client, long now, Map<String, Object> result) {
        if (start == 0) {
            start = now;
            for (String cmd :
                    new String[] {
                        "kill @e[type=!minecraft:player]",
                        "gamemode creative @a",
                        "fill 0 64 1 10 64 14 minecraft:smooth_stone",
                        "fill 0 65 1 10 70 14 minecraft:air",
                        "fill 1 65 4 9 68 4 minecraft:gray_concrete",
                        "tp @a 5.5 65 12.5 180 3",
                        "summon item_frame 3 66 5 {Facing:3b,Fixed:1b,Invulnerable:1b}",
                        "summon item_frame 5 66 5 {Facing:3b,Fixed:1b,Invulnerable:1b,Item:{id:\"minecraft:stone\",count:1}}",
                        "summon armor_stand 7.5 65 5.5 {NoGravity:1b,ShowArms:1b,Invulnerable:1b}"
                    }) WorldMaterialsProbe.command(client, cmd);
            return false;
        }
        if (now - start > 40_000_000_000L)
            throw new IllegalStateException("Entity fixture timeout");
        if (lastFrame == 0) {
            for (var entity : client.level.entitiesForRendering()) {
                if (entity.blockPosition().getZ() != 5) continue;
                int x = entity.blockPosition().getX();
                if (entity instanceof ItemFrame f && x == 3 && f.getItem().isEmpty())
                    targets[0] = f;
                if (entity instanceof ItemFrame f && x == 5 && !f.getItem().isEmpty())
                    targets[1] = f;
                if (entity instanceof ArmorStand && x == 7) targets[2] = entity;
            }
            if (Arrays.asList(targets).contains(null)) return false;
        }
        long current = BlockEntityPublications.restBlockers().get("(frames)");
        if (current == lastFrame) return false;
        lastFrame = current;
        for (int i = 0; i < targets.length; i++) {
            if (targets[i].isRemoved()) missing++;
        }
        if (frame == WARM + 32 || frame == WARM + 68 || frame == WARM + NAMES + 30)
            EntityTakeoverProbe.screenshot(client, "listener-" + frame + ".png");
        frame++;
        // A mod can change the renderer's layer list after the body is already asleep.
        if (frame == -EFFECT) {
            initialSelections = selections();
            RendererReplacementProbe.installGlow(client);
        }
        if (frame == 0) {
            long reused = selections() - initialSelections;
            int calls = RendererReplacementProbe.removeGlow();
            result.put("temporaryLayerSelections", reused);
            result.put("temporaryLayerCalls", calls);
            if (calls != EFFECT || reused != EFFECT * 2)
                result.put("failure", "Layer change did not wake exactly the affected stand");
        }
        if (frame == WARM) {
            initialSelections = selections();
            NeoForge.EVENT_BUS.addListener(EntityPublicationProbe::name);
        }
        if (frame == WARM + NAMES) {
            done = (int) (selections() - initialSelections);
            for (int calls : names)
                if (calls != NAMES) throw new IllegalStateException("Missing name event");
            result.put("nameOnlyCalls", names.clone());
            result.put("nameOnlySelected", done);
            result.put("directDraws", drawn);
            NeoForge.EVENT_BUS.addListener(EntityPublicationProbe::item);
            NeoForge.EVENT_BUS.addListener(EntityPublicationProbe::before);
            NeoForge.EVENT_BUS.addListener(EntityPublicationProbe::after);
        }
        if (frame < WARM + NAMES + BODIES) return false;
        result.put("bodyListenersSelected", selections() - initialSelections - done);
        result.put("liveNameCalls", names.clone());
        result.put("itemEvents", items);
        result.put("livingPre", living);
        result.put("livingPost", post);
        result.put("missing", missing);
        if (names[0] != NAMES + BODIES
                || names[1] != NAMES + BODIES
                || names[2] != NAMES + BODIES / 2
                || items != BODIES
                || living != BODIES
                || post != BODIES / 2
                || drawn != NAMES / 2
                || missing != 0
                || done != NAMES * targets.length
                || selections() - initialSelections - done != BODIES)
            result.put("failure", "Listener callbacks or independent body reuse lost");
        return true;
    }
}
