package com.radiance.platform.neoforge;

import com.mojang.blaze3d.vertex.VertexFormat;
import com.radiance.Radiance;
import com.radiance.client.RadianceClient;
import com.radiance.client.shader.ShaderRegistry;
import java.util.List;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.ReceivingLevelScreen;
import net.minecraft.client.renderer.GameRenderer;
import net.minecraft.world.item.CreativeModeTabs;
import net.neoforged.api.distmarker.Dist;
import net.neoforged.fml.common.Mod;
import net.neoforged.neoforge.client.CreativeModeTabSearchRegistry;
import net.neoforged.neoforge.client.event.ScreenEvent;
import net.neoforged.neoforge.common.NeoForge;

@Mod(value = Radiance.MOD_ID, dist = Dist.CLIENT)
public final class RadianceNeoForge {

    public RadianceNeoForge() {
        RadianceClient.initialize();
        NeoForge.EVENT_BUS.addListener(RadianceNeoForge::prepareCreativeInventory);
    }

    private static void prepareCreativeInventory(ScreenEvent.Closing event) {
        if (!(event.getScreen() instanceof ReceivingLevelScreen)) return;
        Minecraft client = Minecraft.getInstance();
        var player = client.player;
        if (player == null || client.gameMode == null || !client.gameMode.hasInfiniteItems())
            return;

        // Mods can replace the shader sources after resource reload. Warm the live item variant
        // even when the tab contents are still cached.
        ShaderRegistry.warmup(
                GameRenderer.getRendertypeEntitySolidShader(), VertexFormat.Mode.QUADS);

        // Tab builders run mod callbacks on the client thread. Use the loading screen, once the
        // connection's registries and player permissions are available.
        var registries = player.level().registryAccess();
        boolean operator =
                player.canUseGameMasterBlocks() && client.options.operatorItemsTab().get();
        if (!CreativeModeTabs.tryRebuildTabContents(
                player.connection.enabledFeatures(), operator, registries)) return;

        // CreativeModeInventoryScreen skips search indexing when the tab cache is current.
        var trees = player.connection.searchTrees();
        for (var tab : CreativeModeTabs.allTabs()) {
            if (!tab.hasSearchBar()) continue;
            var items = List.copyOf(tab.getDisplayItems());
            trees.updateCreativeTooltips(
                    registries, items, CreativeModeTabSearchRegistry.getNameSearchKey(tab));
            trees.updateCreativeTags(items, CreativeModeTabSearchRegistry.getTagSearchKey(tab));
        }
    }
}
