// SPDX-License-Identifier: MIT
package org.mobilenixos.instantnoodle.blanktag;

final class Session {
    int generation, total, removed;
    boolean running, pending;
    String state = "idle";

    int begin() {
        generation++;
        running = true;
        pending = false;
        state = "ready";
        return generation;
    }

    void stop(String reason) {
        running = pending = false;
        generation++;
        state = reason;
    }

    boolean detect(int token) {
        if (!running || token != generation) return false;
        if (pending) {
            stop("duplicate");
            return false;
        }
        total++;
        pending = true;
        state = "present";
        return true;
    }

    boolean finish(int token, int number) {
        if (!running || token != generation || !pending || number != total) return false;
        removed++;
        pending = false;
        state = "removed";
        return true;
    }
}
