package com.radiance.render.contract;

import java.util.List;
import java.util.Objects;

/** Ordered composition of the layers collected for one source. */
public final class TakeoverSubmission {
    private TakeoverSubmission() {}

    public enum LayerKind {
        EYES,
        ENERGY,
        SURFACE_COATING,
        DECORATION
    }

    public enum Composition {
        EYE_OWNER,
        SURFACE_OWNER,
        SOURCE_ORDER
    }

    /** Source order is retained; this describes execution, it never reorders source callbacks. */
    public record Layer(int order, LayerKind kind, Composition composition) {
        public Layer {
            if (order < 0) throw new IllegalArgumentException("Negative layer order");
            Objects.requireNonNull(kind);
            Objects.requireNonNull(composition);
        }
    }

    public record LayerPlan(List<Layer> layers) {
        public LayerPlan {
            layers = List.copyOf(layers);
            int previous = -1;
            for (var layer : layers) {
                if (layer.order <= previous) throw new IllegalArgumentException("Layer order");
                previous = layer.order;
            }
        }

        public boolean eyeOwner() {
            for (int i = 0; i < layers.size(); i++)
                if (layers.get(i).composition == Composition.EYE_OWNER) return true;
            return false;
        }

        public boolean surfaceOwner() {
            boolean surface = false;
            for (int i = 0; i < layers.size(); i++) {
                var composition = layers.get(i).composition;
                if (composition == Composition.EYE_OWNER) return false;
                surface |= composition == Composition.SURFACE_OWNER;
            }
            return surface;
        }
    }
}
