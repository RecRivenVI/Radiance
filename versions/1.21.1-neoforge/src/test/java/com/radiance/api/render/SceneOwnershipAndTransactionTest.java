package com.radiance.api.render;

import static org.junit.jupiter.api.Assertions.*;

import com.radiance.client.render.RenderCaptureContract;
import com.radiance.render.contract.DrawTargetContract;
import com.radiance.render.contract.SceneOwnership;
import java.util.Optional;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.BeforeEach;
import org.junit.jupiter.api.Test;

class SceneOwnershipAndTransactionTest {
    @BeforeEach
    @AfterEach
    void resetState() {
        OutputOwnership.clear();
        OutputTransaction.clearFailuresForTest();
    }

    @Test
    void solePublisherAndMultiRoleCompositionPerEpoch() {
        var epoch1 = new SceneOwnership.Epoch(1L, 10L, 1L);
        OutputOwnership.beginEpoch(epoch1);

        var worldTarget =
                new SceneOwnership.TargetKey(
                        1L,
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        42L);
        var priorityTarget =
                new SceneOwnership.TargetKey(
                        1L,
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.PRIORITY,
                        42L);
        var maskTarget =
                new SceneOwnership.TargetKey(
                        1L,
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.MASK,
                        42L);

        assertEquals(
                SceneOwnership.ClaimStatus.ACQUIRED,
                OutputOwnership.claim(worldTarget, epoch1, "radiance_extra:flywheel").status());
        assertEquals(
                SceneOwnership.ClaimStatus.RENEWED,
                OutputOwnership.claim(worldTarget, epoch1, "radiance_extra:flywheel").status());

        var conflict = OutputOwnership.tryClaim(worldTarget, epoch1, "radiance:vanilla");
        assertEquals(SceneOwnership.ClaimStatus.CONFLICT, conflict.status());
        assertEquals("radiance_extra:flywheel", conflict.activePublisher());
        assertThrows(
                IllegalStateException.class,
                () -> OutputOwnership.claim(worldTarget, epoch1, "radiance:vanilla"));

        // Same subject may own distinct output roles simultaneously in the same epoch.
        OutputOwnership.claim(priorityTarget, epoch1, "radiance:priority_outline");
        OutputOwnership.claim(maskTarget, epoch1, "radiance_extra:sable_water");
        assertEquals(
                Set.of(
                        SceneOwnership.OutputRole.WORLD,
                        SceneOwnership.OutputRole.PRIORITY,
                        SceneOwnership.OutputRole.MASK),
                OutputOwnership.rolesOf(1L, SceneOwnership.ViewDomain.MAIN_WORLD, 42L));

        // Stale epoch claim is rejected without disturbing current publisher.
        var staleEpoch = new SceneOwnership.Epoch(1L, 9L, 1L);
        assertEquals(
                SceneOwnership.ClaimStatus.STALE_EPOCH,
                OutputOwnership.tryClaim(worldTarget, staleEpoch, "radiance_extra:flywheel")
                        .status());
        assertThrows(
                IllegalStateException.class,
                () -> OutputOwnership.claim(worldTarget, staleEpoch, "radiance_extra:flywheel"));

        assertFalse(OutputOwnership.release(worldTarget, epoch1, "wrong_owner"));
        assertTrue(
                OutputOwnership.transfer(worldTarget, epoch1, "radiance_extra:flywheel", "next"));
        assertEquals(Optional.of("next"), OutputOwnership.publisherOf(worldTarget));

        // Advancing epoch clears previous frame claims cleanly.
        var epoch2 = new SceneOwnership.Epoch(1L, 11L, 1L);
        OutputOwnership.beginEpoch(epoch2);
        assertTrue(OutputOwnership.publisherOf(worldTarget).isEmpty());
    }

    @Test
    void worldTransaction2BRollbackIsolatesMidCallbackFailure() {
        var epoch = new SceneOwnership.Epoch(2L, 20L, 1L);
        OutputOwnership.beginEpoch(epoch);

        var targetA =
                new SceneOwnership.TargetKey(
                        0L,
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        101L);
        var targetB =
                new SceneOwnership.TargetKey(
                        0L,
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        102L);
        var targetC =
                new SceneOwnership.TargetKey(
                        0L,
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        103L);

        AtomicBoolean rolledBackA = new AtomicBoolean();
        assertTrue(
                OutputTransaction.runWorldIsolated(
                        "source:a",
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        "entities",
                        () -> rolledBackA.set(true),
                        tx -> tx.claimTarget(targetA, epoch)));
        assertFalse(rolledBackA.get());
        assertEquals(Optional.of("source:a"), OutputOwnership.publisherOf(targetA));

        AtomicBoolean rolledBackB = new AtomicBoolean();
        AtomicBoolean committedB = new AtomicBoolean();
        assertFalse(
                OutputTransaction.runWorldIsolated(
                        "source:b",
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        "entities",
                        () -> rolledBackB.set(true),
                        tx -> {
                            tx.claimTarget(targetB, epoch);
                            assertEquals(
                                    Optional.of("source:b"), OutputOwnership.publisherOf(targetB));
                            throw new UnsupportedDraw("malformed mesh mid-callback");
                        }));
        assertTrue(rolledBackB.get());
        assertFalse(committedB.get());
        assertTrue(
                OutputOwnership.publisherOf(targetB).isEmpty(),
                "Uncommitted target ownership must be released on 2B rollback");
        assertEquals(
                Optional.of("source:a"),
                OutputOwnership.publisherOf(targetA),
                "Sibling object A ownership must survive B's rollback");
        assertEquals(
                DrawTargetContract.ScopeKind.OUTSIDE, RenderCaptureContract.currentScope().kind());

        // Sibling object C continues and commits in the same frame.
        assertTrue(
                OutputTransaction.runWorldIsolated(
                        "source:c",
                        SceneOwnership.ViewDomain.MAIN_WORLD,
                        SceneOwnership.OutputRole.WORLD,
                        "entities",
                        () -> {},
                        tx -> tx.claimTarget(targetC, epoch)));
        assertEquals(Optional.of("source:c"), OutputOwnership.publisherOf(targetC));

        var failures = OutputTransaction.recentFailures();
        assertEquals(1, failures.size());
        var failure = failures.getFirst();
        assertEquals(
                SceneOwnership.FailureBoundary.OWNED_OUTPUT_TRANSACTION_2B, failure.boundary());
        assertEquals("source:b", failure.sourceId());
        assertTrue(failure.rolledBack());
        assertTrue(failure.retryEpoch() > 0L);

        // Fatal errors and VK_ERROR_DEVICE_LOST must never be swallowed as 2B.
        assertThrows(
                AssertionError.class,
                () ->
                        OutputTransaction.runWorldIsolated(
                                "source:fatal",
                                SceneOwnership.ViewDomain.MAIN_WORLD,
                                SceneOwnership.OutputRole.WORLD,
                                "entities",
                                () -> {},
                                tx -> {
                                    throw new AssertionError("fatal assertion");
                                }));
        assertThrows(
                IllegalStateException.class,
                () ->
                        OutputTransaction.runWorldIsolated(
                                "source:lost",
                                SceneOwnership.ViewDomain.MAIN_WORLD,
                                SceneOwnership.OutputRole.WORLD,
                                "entities",
                                () -> {},
                                tx -> {
                                    throw new IllegalStateException(
                                            "Vulkan failed: VK_ERROR_DEVICE_LOST");
                                }));
    }

    @Test
    void guiTransaction2BDiscardsMalformedBatchWhilePreservingTargetAndSaveAndQuit() {
        AtomicInteger guiRole = new AtomicInteger(0);
        AtomicBoolean targetImageAlive = new AtomicBoolean(true);
        AtomicBoolean uncommittedBatchDiscarded = new AtomicBoolean(false);

        boolean ok =
                OutputTransaction.runGuiIsolated(
                        "thirdparty:broken_hud",
                        SceneOwnership.ViewDomain.GUI,
                        2,
                        guiRole::getAndSet,
                        "hud_overlay",
                        () -> {
                            // Discard unpublished staging draw without invalidating target image.
                            uncommittedBatchDiscarded.set(true);
                            assertTrue(targetImageAlive.get());
                        },
                        tx -> {
                            assertEquals(2, guiRole.get());
                            assertEquals(
                                    DrawTargetContract.ScopeKind.GUI,
                                    RenderCaptureContract.currentScope().kind());
                            throw new IllegalStateException("unbalanced GUI matrix/draw");
                        });

        assertFalse(ok);
        assertTrue(uncommittedBatchDiscarded.get());
        assertTrue(targetImageAlive.get(), "Persistent UI target lifetime must remain valid");
        assertEquals(0, guiRole.get(), "GUI draw role must be restored LIFO");
        assertEquals(
                DrawTargetContract.ScopeKind.OUTSIDE, RenderCaptureContract.currentScope().kind());

        // Save & Quit / sibling HUD screen continues working cleanly afterward.
        AtomicBoolean saveAndQuitExecuted = new AtomicBoolean();
        assertTrue(
                OutputTransaction.runGuiIsolated(
                        "minecraft:pause_screen",
                        SceneOwnership.ViewDomain.GUI,
                        0,
                        guiRole::getAndSet,
                        "save_and_quit",
                        () -> {},
                        tx -> saveAndQuitExecuted.set(true)));
        assertTrue(saveAndQuitExecuted.get());
        assertEquals(1, OutputTransaction.recentFailures().size());
        assertEquals(
                SceneOwnership.ViewDomain.GUI,
                OutputTransaction.recentFailures().getFirst().view());
    }
}
