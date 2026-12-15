package com.radiance.api.render;

import com.radiance.client.proxy.world.ChunkProxy;
import java.util.ArrayList;
import java.util.Collection;
import java.util.List;
import java.util.function.BooleanSupplier;
import java.util.function.Function;
import net.minecraft.core.BlockPos;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.block.entity.BlockEntity;

/** Holds current section publications until all watched replacements are GPU-ready. */
public final class SectionHandoff implements AutoCloseable {
    private static final org.slf4j.Logger LOG = com.mojang.logging.LogUtils.getLogger();
    private final long epoch = ChunkProxy.sectionEpoch();
    private final long handle = ChunkProxy.beginHandoffNative();
    private long nextReport = System.nanoTime() + 15_000_000_000L;
    private int blockingParticipant = -1;
    private boolean sealed, nativeSealed, committed, closed;
    private Throwable publicationFailure;
    private final List<Participant> participants = new ArrayList<>();

    /** A source's prepared replacements; callbacks run before this frame's scene is consumed. */
    public interface Participant {
        boolean ready();

        void publish();

        /** Release holds on invalidation, including before a replacement could be prepared. */
        void cancel();
    }

    /** Ordinary block renderers join the same handoff as the source's own instances. */
    public static Participant transferBlockEntities(
            Level level,
            Object from,
            Object to,
            Function<BlockPos, BlockPos> mapping,
            Collection<BlockPos> destination,
            Function<BlockPos, BlockEntity> lookup) {
        return BlockEntityPublications.transfer(level, from, to, mapping, destination, lookup);
    }

    public static Participant retainBlockEntities(
            Level level, Object source, BooleanSupplier ready) {
        return BlockEntityPublications.retainSource(level, source, ready);
    }

    public void participant(Participant participant) {
        if (sealed || closed) throw new IllegalStateException("Handoff is not collecting members");
        participants.add(java.util.Objects.requireNonNull(participant));
    }

    public void sections(SectionScene scene) {
        if (sealed || closed) throw new IllegalStateException("Handoff is not collecting members");
        scene.hold(handle);
    }

    public void world(BlockPos minimum, BlockPos maximum) {
        if (sealed || closed) throw new IllegalStateException("Handoff is not collecting members");
        ChunkProxy.holdWorldSections(handle, minimum, maximum);
    }

    /** Discovery is not a transfer unless this area has published content being replaced. */
    public boolean worldChanges(BlockPos minimum, BlockPos maximum) {
        if (sealed || closed) throw new IllegalStateException("Handoff is not collecting members");
        return ChunkProxy.holdChangedWorldSections(handle, minimum, maximum);
    }

    public void seal() {
        sealed = true;
        prepareCommit();
    }

    /** Prepare every joined handoff before trying any commit; no participant may publish early. */
    public void prepareCommit() {
        if (!sealed || closed || nativeSealed) return;
        if (cancelled()) return;
        blockingParticipant = firstBlocked(participants);
        if (blockingParticipant >= 0) return;
        ChunkProxy.sealHandoffNative(handle);
        nativeSealed = true;
    }

    // Each source advances its own readiness. Poll all of them even while one is blocked.
    static int firstBlocked(List<Participant> sources) {
        int first = -1;
        for (int i = 0; i < sources.size(); i++)
            if (!sources.get(i).ready() && first < 0) first = i;
        return first;
    }

    public void join(SectionHandoff other) {
        if (other.cancelled()) return;
        if (sealed || closed || other.closed)
            throw new IllegalStateException("Handoff is not collecting members");
        ChunkProxy.joinHandoffNative(handle, other.handle);
    }

    /** Called before selecting this frame's local models, never from a worker or GPU callback. */
    public boolean tryCommit() {
        rethrowPublicationFailure();
        if (cancelled()) return false;
        prepareCommit();
        if (committed) return true;
        if (!nativeSealed || closed || !ChunkProxy.commitHandoff(handle)) {
            long now = System.nanoTime();
            if (!closed && now >= nextReport) {
                nextReport = now + 30_000_000_000L;
                LOG.info("Section handoff {} still waiting: {}", handle, waitingReason());
            }
            return false;
        }
        committed = true;
        int published = 0;
        try {
            for (; published < participants.size(); published++)
                participants.get(published).publish();
        } catch (RuntimeException | Error failure) {
            // Native holds have already been released. Retrying publication would duplicate
            // completed participants, and cancelling those participants would undo live content.
            publicationFailure = failure;
            closed = true;
            var cleanup = new com.radiance.client.render.LifecycleCleanup();
            cleanup.run(this::rethrowPublicationFailure);
            if (epoch == ChunkProxy.sectionEpoch())
                cleanup.run(() -> ChunkProxy.closeHandoffNative(handle));
            for (int i = published; i < participants.size(); i++)
                cleanup.run(participants.get(i)::cancel);
            participants.clear();
            cleanup.rethrow();
        }
        return true;
    }

    private void rethrowPublicationFailure() {
        if (publicationFailure instanceof RuntimeException failure) throw failure;
        if (publicationFailure instanceof Error failure) throw failure;
    }

    /** An expired platform epoch cancels this scope; it never addresses a new world's tokens. */
    public boolean cancelled() {
        if (!closed && epoch != ChunkProxy.sectionEpoch()) close();
        return closed && !committed;
    }

    /** On-demand diagnostics only; no per-frame traversal of held native sections. */
    public String waitingReason() {
        if (publicationFailure != null) return "publication-failed";
        if (cancelled()) return "cancelled";
        if (committed) return "committed";
        return (blockingParticipant >= 0 ? "source-participant=" + blockingParticipant + "; " : "")
                + ChunkProxy.handoffStatusNative(handle);
    }

    @Override
    public void close() {
        if (closed) return;
        closed = true;
        var cleanup = new com.radiance.client.render.LifecycleCleanup();
        if (epoch == ChunkProxy.sectionEpoch())
            cleanup.run(() -> ChunkProxy.closeHandoffNative(handle));
        if (!committed) for (var participant : participants) cleanup.run(participant::cancel);
        participants.clear();
        cleanup.rethrow();
    }
}
