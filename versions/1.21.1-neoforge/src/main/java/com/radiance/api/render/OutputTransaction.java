package com.radiance.api.render;

import com.radiance.client.RadianceClient;
import com.radiance.client.render.RenderCaptureContract;
import com.radiance.render.contract.DrawTargetContract;
import com.radiance.render.contract.SceneOwnership;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.HashSet;
import java.util.List;
import java.util.Objects;
import java.util.Set;
import java.util.function.Consumer;
import java.util.function.IntUnaryOperator;
import net.minecraft.world.phys.Vec3;

/**
 * Explicit object/view-level unpublished output transaction ({@code 2B} / {@code UI-2B}).
 *
 * <p>Only work inside an owned, unpublished transaction is rolled back when a producer callback
 * throws a recoverable {@link RuntimeException}. Already-published scenes, other objects/UI layers,
 * non-owned third-party OpenGL calls, and fatal errors / {@code VK_ERROR_DEVICE_LOST} remain
 * outside this rollback guarantee.
 */
public final class OutputTransaction implements AutoCloseable {
    private static final int MAX_RECORDED_FAILURES = 128;
    private static final Deque<SceneOwnership.TransactionFailure> RECENT_FAILURES =
            new ArrayDeque<>(MAX_RECORDED_FAILURES);
    private static final Set<String> LOGGED_FAILURE_KEYS = new HashSet<>();

    private record ClaimedTarget(
            SceneOwnership.TargetKey target, SceneOwnership.Epoch epoch, String publisherId) {}

    private final String sourceId;
    private final SceneOwnership.ViewDomain view;
    private final SceneOwnership.OutputRole role;
    private final String stage;
    private final RenderCaptureContract.ScopeToken captureScope;
    private final WorldScene.StageToken worldStage;
    private final IntUnaryOperator guiRoleRestorer;
    private final int previousGuiRole;
    private final boolean restoreGuiRole;
    private final List<Runnable> rollbackHooks = new ArrayList<>();
    private final List<ClaimedTarget> claimedTargets = new ArrayList<>();
    private final Thread ownerThread;
    private boolean committed;
    private boolean closed;

    private OutputTransaction(
            String sourceId,
            SceneOwnership.ViewDomain view,
            SceneOwnership.OutputRole role,
            String stage,
            RenderCaptureContract.ScopeToken captureScope,
            WorldScene.StageToken worldStage,
            IntUnaryOperator guiRoleRestorer,
            int previousGuiRole,
            boolean restoreGuiRole,
            Runnable initialRollbackHook) {
        this.sourceId = Objects.requireNonNull(sourceId, "sourceId");
        this.view = Objects.requireNonNull(view, "view");
        this.role = Objects.requireNonNull(role, "role");
        this.stage = Objects.requireNonNull(stage, "stage");
        this.captureScope = captureScope;
        this.worldStage = worldStage;
        this.guiRoleRestorer = guiRoleRestorer;
        this.previousGuiRole = previousGuiRole;
        this.restoreGuiRole = restoreGuiRole;
        if (initialRollbackHook != null) {
            this.rollbackHooks.add(initialRollbackHook);
        }
        this.ownerThread = Thread.currentThread();
    }

    public static OutputTransaction openWorld(
            String sourceId,
            SceneOwnership.ViewDomain view,
            SceneOwnership.OutputRole role,
            String stage,
            Runnable rollbackHook) {
        Objects.requireNonNull(sourceId, "sourceId");
        Objects.requireNonNull(view, "view");
        Objects.requireNonNull(role, "role");
        Objects.requireNonNull(stage, "stage");
        WorldScene.StageToken stageToken = null;
        if (view != SceneOwnership.ViewDomain.GUI
                && view != SceneOwnership.ViewDomain.OFFSCREEN
                && WorldScene.capturingWorld()) {
            stageToken =
                    WorldScene.enterStage(
                            WorldScene.StageKey.from(stage),
                            WorldScene.CoordinateSpace.CAMERA_SHIFT,
                            Vec3.ZERO,
                            WorldScene.TargetKind.DEFAULT_WORLD,
                            sourceId);
        }
        RenderCaptureContract.ScopeToken scope =
                RenderCaptureContract.enter(
                        DrawTargetContract.ScopeKind.WORLD_STAGE, sourceId + ":" + stage);
        return new OutputTransaction(
                sourceId, view, role, stage, scope, stageToken, null, 0, false, rollbackHook);
    }

    public static OutputTransaction openGui(
            String sourceId,
            SceneOwnership.ViewDomain view,
            int guiRole,
            IntUnaryOperator setGuiRole,
            String stage,
            Runnable rollbackHook) {
        Objects.requireNonNull(sourceId, "sourceId");
        Objects.requireNonNull(view, "view");
        Objects.requireNonNull(stage, "stage");
        SceneOwnership.OutputRole outputRole =
                view == SceneOwnership.ViewDomain.OFFSCREEN
                        ? SceneOwnership.OutputRole.OFFSCREEN_PREVIEW
                        : SceneOwnership.OutputRole.UI;
        int prevRole = 0;
        boolean hasRole = setGuiRole != null;
        if (hasRole) {
            prevRole = setGuiRole.applyAsInt(guiRole);
        }
        RenderCaptureContract.ScopeToken scope =
                RenderCaptureContract.enter(
                        DrawTargetContract.ScopeKind.GUI, sourceId + ":" + stage);
        return new OutputTransaction(
                sourceId,
                view,
                outputRole,
                stage,
                scope,
                null,
                setGuiRole,
                prevRole,
                hasRole,
                rollbackHook);
    }

    public static boolean runWorldIsolated(
            String sourceId,
            SceneOwnership.ViewDomain view,
            SceneOwnership.OutputRole role,
            String stage,
            Runnable rollbackHook,
            Consumer<OutputTransaction> body) {
        Objects.requireNonNull(body, "body");
        try (OutputTransaction tx = openWorld(sourceId, view, role, stage, rollbackHook)) {
            body.accept(tx);
            if (!tx.isCommitted()) {
                tx.commit();
            }
            return true;
        } catch (RuntimeException failure) {
            if (isDeviceLostFailure(failure)) {
                throw failure;
            }
            recordFailure(
                    new SceneOwnership.TransactionFailure(
                            SceneOwnership.FailureBoundary.OWNED_OUTPUT_TRANSACTION_2B,
                            sourceId,
                            view,
                            role,
                            stage,
                            formatReason(failure),
                            true,
                            nextRetryEpoch()));
            return false;
        }
    }

    public static boolean runGuiIsolated(
            String sourceId,
            SceneOwnership.ViewDomain view,
            int guiRole,
            IntUnaryOperator setGuiRole,
            String stage,
            Runnable rollbackHook,
            Consumer<OutputTransaction> body) {
        Objects.requireNonNull(body, "body");
        SceneOwnership.OutputRole outputRole =
                view == SceneOwnership.ViewDomain.OFFSCREEN
                        ? SceneOwnership.OutputRole.OFFSCREEN_PREVIEW
                        : SceneOwnership.OutputRole.UI;
        try (OutputTransaction tx =
                openGui(sourceId, view, guiRole, setGuiRole, stage, rollbackHook)) {
            body.accept(tx);
            if (!tx.isCommitted()) {
                tx.commit();
            }
            return true;
        } catch (RuntimeException failure) {
            if (isDeviceLostFailure(failure)) {
                throw failure;
            }
            recordFailure(
                    new SceneOwnership.TransactionFailure(
                            SceneOwnership.FailureBoundary.OWNED_OUTPUT_TRANSACTION_2B,
                            sourceId,
                            view,
                            outputRole,
                            stage,
                            formatReason(failure),
                            true,
                            nextRetryEpoch()));
            return false;
        }
    }

    public void claimTarget(SceneOwnership.TargetKey target, SceneOwnership.Epoch epoch) {
        requireOwnerAndOpen();
        OutputOwnership.claim(target, epoch, sourceId);
        claimedTargets.add(new ClaimedTarget(target, epoch, sourceId));
    }

    public void onRollback(Runnable hook) {
        requireOwnerAndOpen();
        rollbackHooks.add(Objects.requireNonNull(hook, "hook"));
    }

    public boolean isCommitted() {
        return committed;
    }

    public void commit() {
        requireOwnerAndOpen();
        if (worldStage != null) {
            worldStage.commit();
        }
        committed = true;
    }

    @Override
    public void close() {
        if (closed) return;
        if (Thread.currentThread() != ownerThread) {
            throw new IllegalStateException("OutputTransaction closed from another thread");
        }
        closed = true;
        Throwable failure = null;

        if (!committed) {
            for (int i = rollbackHooks.size() - 1; i >= 0; i--) {
                try {
                    rollbackHooks.get(i).run();
                } catch (RuntimeException | Error cleanup) {
                    failure = recordCleanupFailure(failure, cleanup);
                }
            }
            for (int i = claimedTargets.size() - 1; i >= 0; i--) {
                ClaimedTarget claimed = claimedTargets.get(i);
                try {
                    OutputOwnership.release(
                            claimed.target(), claimed.epoch(), claimed.publisherId());
                } catch (RuntimeException | Error cleanup) {
                    failure = recordCleanupFailure(failure, cleanup);
                }
            }
        }

        if (captureScope != null) {
            try {
                captureScope.close();
            } catch (RuntimeException | Error cleanup) {
                failure = recordCleanupFailure(failure, cleanup);
            }
        }
        if (restoreGuiRole && guiRoleRestorer != null) {
            try {
                guiRoleRestorer.applyAsInt(previousGuiRole);
            } catch (RuntimeException | Error cleanup) {
                failure = recordCleanupFailure(failure, cleanup);
            }
        }
        if (worldStage != null) {
            try {
                worldStage.close();
            } catch (RuntimeException | Error cleanup) {
                failure = recordCleanupFailure(failure, cleanup);
            }
        }

        if (failure instanceof RuntimeException runtime) throw runtime;
        if (failure instanceof Error error) throw error;
    }

    public static synchronized void recordFailure(SceneOwnership.TransactionFailure failure) {
        Objects.requireNonNull(failure, "failure");
        if (RECENT_FAILURES.size() >= MAX_RECORDED_FAILURES) {
            RECENT_FAILURES.removeFirst();
        }
        RECENT_FAILURES.addLast(failure);
        String dedupKey =
                failure.boundary()
                        + "|"
                        + failure.sourceId()
                        + "|"
                        + failure.view()
                        + "|"
                        + failure.role()
                        + "|"
                        + failure.stage();
        if (LOGGED_FAILURE_KEYS.size() < MAX_RECORDED_FAILURES
                && LOGGED_FAILURE_KEYS.add(dedupKey)) {
            RadianceClient.LOGGER.warn(
                    "Isolated failure [{}] source={} view={} role={} stage={} rolledBack={} retryEpoch={}: {}",
                    failure.boundary(),
                    failure.sourceId(),
                    failure.view(),
                    failure.role(),
                    failure.stage(),
                    failure.rolledBack(),
                    failure.retryEpoch(),
                    failure.reason());
        }
    }

    public static synchronized List<SceneOwnership.TransactionFailure> recentFailures() {
        return List.copyOf(RECENT_FAILURES);
    }

    public static synchronized void clearFailuresForTest() {
        RECENT_FAILURES.clear();
        LOGGED_FAILURE_KEYS.clear();
    }

    public static boolean isDeviceLostFailure(Throwable failure) {
        Throwable cursor = failure;
        int depth = 0;
        while (cursor != null && depth++ < 32) {
            String message = cursor.getMessage();
            if (message != null && message.contains("VK_ERROR_DEVICE_LOST")) {
                return true;
            }
            cursor = cursor.getCause();
        }
        return false;
    }

    private void requireOwnerAndOpen() {
        if (Thread.currentThread() != ownerThread) {
            throw new IllegalStateException("OutputTransaction used from another thread");
        }
        if (closed) {
            throw new IllegalStateException("OutputTransaction is already closed");
        }
    }

    private static long nextRetryEpoch() {
        return Math.max(1L, RenderPlatform.resourceEpoch() + 1L);
    }

    private static String formatReason(Throwable failure) {
        String msg = failure.getMessage();
        return (msg == null || msg.isBlank())
                ? failure.getClass().getSimpleName()
                : failure.getClass().getSimpleName() + ": " + msg;
    }

    private static Throwable recordCleanupFailure(Throwable primary, Throwable cleanup) {
        if (primary == null) return cleanup;
        if (primary != cleanup) primary.addSuppressed(cleanup);
        return primary;
    }
}
