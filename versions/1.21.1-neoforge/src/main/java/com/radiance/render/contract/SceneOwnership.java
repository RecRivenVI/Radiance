package com.radiance.render.contract;

import java.util.Objects;

/** Value contracts for unique output ownership, view/role epochs, and isolated failure causes. */
public final class SceneOwnership {
    private SceneOwnership() {}

    public enum ViewDomain {
        MAIN_WORLD,
        FIRST_PERSON,
        PRIORITY_OVERLAY,
        OFFSCREEN,
        GUI
    }

    public enum OutputRole {
        WORLD,
        FIRST_PERSON_HAND,
        PRIORITY,
        ENVIRONMENT,
        MASK,
        OFFSCREEN_PREVIEW,
        UI
    }

    public enum FailureBoundary {
        OWNED_OUTPUT_TRANSACTION_2B,
        OPTIONAL_FAMILY_ADMISSION,
        WORLD_PARTICIPATION_FAKE_LEVEL,
        BAD_RESOURCE_LABPBR_FALLBACK,
        OPTIONAL_SDK_DEGRADATION
    }

    public enum ClaimStatus {
        ACQUIRED,
        RENEWED,
        CONFLICT,
        STALE_EPOCH
    }

    public record Epoch(long worldEpoch, long sceneEpoch, long resourceEpoch) {
        public Epoch {
            if (worldEpoch < 0 || sceneEpoch < 0 || resourceEpoch < 0)
                throw new IllegalArgumentException("Negative ownership epoch");
        }

        public boolean matches(Epoch other) {
            return other != null
                    && worldEpoch == other.worldEpoch
                    && sceneEpoch == other.sceneEpoch
                    && resourceEpoch == other.resourceEpoch;
        }
    }

    public record TargetKey(long spaceId, ViewDomain view, OutputRole role, long subjectId) {
        public TargetKey {
            if (spaceId < 0) throw new IllegalArgumentException("Negative space identity");
            Objects.requireNonNull(view, "view");
            Objects.requireNonNull(role, "role");
            if (subjectId == 0L) throw new IllegalArgumentException("Zero subject identity");
        }
    }

    public record ClaimResult(ClaimStatus status, String activePublisher, String reason) {
        public ClaimResult {
            Objects.requireNonNull(status, "status");
            activePublisher = Objects.requireNonNullElse(activePublisher, "");
            if (Objects.requireNonNull(reason, "reason").isBlank())
                throw new IllegalArgumentException("Blank claim reason");
        }
    }

    public record TransactionFailure(
            FailureBoundary boundary,
            String sourceId,
            ViewDomain view,
            OutputRole role,
            String stage,
            String reason,
            boolean rolledBack,
            long retryEpoch) {
        public TransactionFailure {
            Objects.requireNonNull(boundary, "boundary");
            if (Objects.requireNonNull(sourceId, "sourceId").isBlank())
                throw new IllegalArgumentException("Blank sourceId");
            Objects.requireNonNull(view, "view");
            Objects.requireNonNull(role, "role");
            if (Objects.requireNonNull(stage, "stage").isBlank())
                throw new IllegalArgumentException("Blank stage");
            if (Objects.requireNonNull(reason, "reason").isBlank())
                throw new IllegalArgumentException("Blank reason");
            if (retryEpoch < 0) throw new IllegalArgumentException("Negative retryEpoch");
        }
    }
}
