package com.radiance.api.render;

import com.radiance.render.contract.SceneOwnership;
import java.util.EnumSet;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Objects;
import java.util.Optional;
import java.util.Set;

/**
 * Authoritative per-epoch registry enforcing a single publisher per (space, view, role, subject),
 * while allowing one subject to compose multiple distinct output roles in the same epoch.
 */
public final class OutputOwnership {
    private static SceneOwnership.Epoch activeEpoch;
    private static final Map<SceneOwnership.TargetKey, String> CLAIMS = new LinkedHashMap<>();

    private OutputOwnership() {}

    public static synchronized void beginEpoch(SceneOwnership.Epoch epoch) {
        Objects.requireNonNull(epoch, "epoch");
        if (activeEpoch == null || !activeEpoch.matches(epoch)) {
            CLAIMS.clear();
            activeEpoch = epoch;
        }
    }

    public static synchronized SceneOwnership.Epoch currentEpoch() {
        return activeEpoch;
    }

    public static synchronized SceneOwnership.ClaimResult tryClaim(
            SceneOwnership.TargetKey target, SceneOwnership.Epoch epoch, String publisherId) {
        Objects.requireNonNull(target, "target");
        Objects.requireNonNull(epoch, "epoch");
        if (Objects.requireNonNull(publisherId, "publisherId").isBlank()) {
            throw new IllegalArgumentException("Blank publisherId");
        }
        if (activeEpoch == null || !activeEpoch.matches(epoch)) {
            return new SceneOwnership.ClaimResult(
                    SceneOwnership.ClaimStatus.STALE_EPOCH,
                    "",
                    "Ownership claim rejected due to epoch mismatch: active="
                            + activeEpoch
                            + ", requested="
                            + epoch);
        }
        String existing = CLAIMS.get(target);
        if (existing == null) {
            CLAIMS.put(target, publisherId);
            return new SceneOwnership.ClaimResult(
                    SceneOwnership.ClaimStatus.ACQUIRED, publisherId, "Claimed sole ownership");
        }
        if (existing.equals(publisherId)) {
            return new SceneOwnership.ClaimResult(
                    SceneOwnership.ClaimStatus.RENEWED,
                    existing,
                    "Renewed ownership for " + publisherId);
        }
        return new SceneOwnership.ClaimResult(
                SceneOwnership.ClaimStatus.CONFLICT,
                existing,
                "Target "
                        + target
                        + " is already published by "
                        + existing
                        + "; rejected duplicate claim from "
                        + publisherId);
    }

    public static synchronized SceneOwnership.ClaimResult claim(
            SceneOwnership.TargetKey target, SceneOwnership.Epoch epoch, String publisherId) {
        SceneOwnership.ClaimResult result = tryClaim(target, epoch, publisherId);
        if (result.status() == SceneOwnership.ClaimStatus.CONFLICT
                || result.status() == SceneOwnership.ClaimStatus.STALE_EPOCH) {
            throw new IllegalStateException(result.reason());
        }
        return result;
    }

    public static synchronized boolean release(
            SceneOwnership.TargetKey target, SceneOwnership.Epoch epoch, String publisherId) {
        if (target == null
                || epoch == null
                || publisherId == null
                || activeEpoch == null
                || !activeEpoch.matches(epoch)) {
            return false;
        }
        String existing = CLAIMS.get(target);
        if (!publisherId.equals(existing)) {
            return false;
        }
        CLAIMS.remove(target);
        return true;
    }

    public static synchronized boolean transfer(
            SceneOwnership.TargetKey target,
            SceneOwnership.Epoch epoch,
            String fromPublisher,
            String toPublisher) {
        Objects.requireNonNull(target, "target");
        Objects.requireNonNull(epoch, "epoch");
        if (Objects.requireNonNull(fromPublisher, "fromPublisher").isBlank()
                || Objects.requireNonNull(toPublisher, "toPublisher").isBlank()) {
            throw new IllegalArgumentException("Blank publisher in transfer");
        }
        if (activeEpoch == null || !activeEpoch.matches(epoch)) {
            return false;
        }
        String existing = CLAIMS.get(target);
        if (!fromPublisher.equals(existing)) {
            return false;
        }
        CLAIMS.put(target, toPublisher);
        return true;
    }

    public static synchronized Optional<String> publisherOf(SceneOwnership.TargetKey target) {
        return Optional.ofNullable(CLAIMS.get(target));
    }

    public static synchronized Set<SceneOwnership.OutputRole> rolesOf(
            long spaceId, SceneOwnership.ViewDomain view, long subjectId) {
        Objects.requireNonNull(view, "view");
        EnumSet<SceneOwnership.OutputRole> roles = EnumSet.noneOf(SceneOwnership.OutputRole.class);
        for (SceneOwnership.TargetKey key : CLAIMS.keySet()) {
            if (key.spaceId() == spaceId && key.view() == view && key.subjectId() == subjectId) {
                roles.add(key.role());
            }
        }
        return Set.copyOf(roles);
    }

    public static synchronized void clear() {
        CLAIMS.clear();
        activeEpoch = null;
    }
}
