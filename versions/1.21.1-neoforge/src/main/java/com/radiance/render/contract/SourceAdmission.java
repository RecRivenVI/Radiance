package com.radiance.render.contract;

import java.util.List;
import java.util.Objects;

/** Value contracts for layered optional source admission and state/epoch divergence. */
public final class SourceAdmission {
    private SourceAdmission() {}

    public enum Stage {
        PRELOAD_PREFLIGHT,
        POSTLOAD_HANDSHAKE,
        STATE_EPOCH_VALIDATION
    }

    public enum Status {
        ADMITTED,
        SKIPPED_ABSENT,
        REJECTED_PREFLIGHT,
        REJECTED_HANDSHAKE,
        DEGRADED_TO_CAPTURE
    }

    public enum FamilyKind {
        CORE_REQUIRED,
        OPTIONAL_ADAPTER
    }

    public record MemberExpectation(String name, String descriptor) {
        public MemberExpectation {
            if (Objects.requireNonNull(name, "name").isBlank())
                throw new IllegalArgumentException("Blank member name");
            if (Objects.requireNonNull(descriptor, "descriptor").isBlank())
                throw new IllegalArgumentException("Blank member descriptor");
        }
    }

    public record ClassExpectation(
            String internalName,
            int maxClassVersion,
            String expectedSuperName,
            List<String> requiredInterfaces,
            List<MemberExpectation> requiredMethods,
            List<MemberExpectation> requiredFields) {
        public ClassExpectation {
            if (Objects.requireNonNull(internalName, "internalName").isBlank())
                throw new IllegalArgumentException("Blank internal class name");
            internalName = internalName.replace('.', '/');
            maxClassVersion =
                    maxClassVersion <= 0 ? (Runtime.version().feature() + 44) : maxClassVersion;
            expectedSuperName =
                    expectedSuperName == null ? "" : expectedSuperName.replace('.', '/');
            requiredInterfaces =
                    requiredInterfaces == null ? List.of() : List.copyOf(requiredInterfaces);
            requiredMethods = requiredMethods == null ? List.of() : List.copyOf(requiredMethods);
            requiredFields = requiredFields == null ? List.of() : List.copyOf(requiredFields);
        }
    }

    public record FamilyVerdict(
            String family,
            FamilyKind kind,
            Stage stage,
            Status status,
            String reason,
            List<String> evidence,
            long resourceEpoch) {
        public FamilyVerdict {
            if (Objects.requireNonNull(family, "family").isBlank())
                throw new IllegalArgumentException("Blank family");
            Objects.requireNonNull(kind, "kind");
            Objects.requireNonNull(stage, "stage");
            Objects.requireNonNull(status, "status");
            if (Objects.requireNonNull(reason, "reason").isBlank())
                throw new IllegalArgumentException("Blank admission reason");
            evidence = evidence == null ? List.of() : List.copyOf(evidence);
            if (resourceEpoch < 0) throw new IllegalArgumentException("Negative resourceEpoch");
        }
    }
}
