package com.radiance.client.render;

/** Attempts each independent cleanup and preserves the first failure and all later causes. */
public final class LifecycleCleanup {
    private Throwable failure;

    public void run(Runnable action) {
        try {
            action.run();
        } catch (RuntimeException | Error problem) {
            if (failure == null) failure = problem;
            else if (failure != problem) failure.addSuppressed(problem);
        }
    }

    public void rethrow() {
        if (failure instanceof RuntimeException runtime) throw runtime;
        if (failure instanceof Error error) throw error;
    }
}
