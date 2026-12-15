package com.radiance.client.render;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.client.pipeline.Pipeline;
import com.radiance.client.pipeline.Presets;
import com.radiance.client.texture.AuxiliaryTextures;
import java.io.ByteArrayInputStream;
import java.nio.charset.StandardCharsets;
import net.minecraft.resources.ResourceLocation;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.BeforeEach;
import org.junit.jupiter.api.Test;

class ClientWorldAndFallbackBoundariesTest {
    @BeforeEach
    @AfterEach
    void resetFailures() {
        RenderFailures.clearFailuresForTest();
    }

    @Test
    void activeAndParticipatingWorldPredicatesExcludeServerAndFakeLevels() {
        Object activeClientLevel = new Object();
        Object activeSableSubLevel = new Object();
        Object serverLevel = new Object();
        Object ponderFakeLevel = new Object();

        // Primary client world checks must accept only the active ClientLevel on the client thread.
        assertTrue(
                ClientWorldBoundary.isActiveClientWorld(
                        true, activeClientLevel, activeClientLevel));
        assertFalse(
                ClientWorldBoundary.isActiveClientWorld(
                        false, activeClientLevel, activeClientLevel));
        assertFalse(ClientWorldBoundary.isActiveClientWorld(true, activeClientLevel, serverLevel));
        assertFalse(
                ClientWorldBoundary.isActiveClientWorld(true, activeClientLevel, ponderFakeLevel));
        assertFalse(ClientWorldBoundary.isActiveClientWorld(true, null, activeClientLevel));

        // Participating checks include active spatial sublevels while isolating Fake/Server levels.
        assertTrue(
                ClientWorldBoundary.isParticipatingClientWorld(
                        true,
                        activeClientLevel,
                        activeSableSubLevel,
                        (primary, candidate) -> candidate == activeSableSubLevel));
        assertFalse(
                ClientWorldBoundary.isParticipatingClientWorld(
                        true,
                        activeClientLevel,
                        ponderFakeLevel,
                        (primary, candidate) -> candidate == activeSableSubLevel));
        assertFalse(
                ClientWorldBoundary.isParticipatingClientWorld(
                        false,
                        activeClientLevel,
                        activeSableSubLevel,
                        (primary, candidate) -> candidate == activeSableSubLevel));
        assertFalse(
                ClientWorldBoundary.isParticipatingClientWorld(
                        true,
                        activeClientLevel,
                        serverLevel,
                        (primary, candidate) -> candidate == activeSableSubLevel));
    }

    @Test
    void corruptAuxiliaryLabPbrTextureFallsBackCleanlyWithoutThrowing() {
        byte[] garbagePng = "NOT_A_VALID_PNG_STREAM".getBytes(StandardCharsets.UTF_8);
        var key =
                new AuxiliaryTextures.CacheKey(
                        AuxiliaryTextures.SPECULAR,
                        ResourceLocation.fromNamespaceAndPath(
                                "minecraft", "textures/block/corrupt_sample.png"));

        var result =
                AuxiliaryTextures.decodeAuxiliaryStream(
                        key, new ByteArrayInputStream(garbagePng), null, null);
        assertNotNull(result);
        assertTrue(result.isMissing());
        assertNull(result.getImage(0));

        var failures = RenderFailures.recentFailures();
        assertEquals(1, failures.size());
        assertEquals(
                RenderFailures.Boundary.BAD_RESOURCE_LABPBR_FALLBACK,
                failures.getFirst().boundary());
    }

    @Test
    void healthyDeviceOptionalSdkDegradesCleanlyWhileDeviceLossHalts() {
        // Healthy device where DLSS failed to initialize falls back deterministically to NRD-FSR.
        String fallback =
                Pipeline.resolveHealthyDeviceSdkFallback(
                        Presets.RT_NRD_DLSS.key,
                        preset -> Presets.RT_NRD_FSR.key.equals(preset),
                        false);
        assertEquals(Presets.RT_NRD_FSR.key, fallback);
        var failures = RenderFailures.recentFailures();
        assertEquals(1, failures.size());
        assertEquals(
                RenderFailures.Boundary.OPTIONAL_SDK_DEGRADATION, failures.getFirst().boundary());

        // Real device loss must never be hidden behind SDK degradation.
        assertTrue(
                Pipeline.isDeviceLostFailure(
                        new RuntimeException(
                                "wrapper",
                                new IllegalStateException("Submit failed: VK_ERROR_DEVICE_LOST"))));
        assertThrows(
                IllegalStateException.class,
                () ->
                        Pipeline.resolveHealthyDeviceSdkFallback(
                                Presets.RT_NRD_DLSS.key, preset -> true, true));
    }
}
