// SPDX-License-Identifier: MIT
package org.mobilenixos.instantnoodle.blanktag;

public final class Test {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    public static void main(String[] args) {
        Session s = new Session();
        int first = s.begin();
        check(!s.finish(first, 0));
        check(s.detect(first) && s.finish(first, 1));
        check(!s.finish(first, 1));
        s.stop("paused");
        check(!s.detect(first));

        int second = s.begin();
        check(!s.detect(first) && s.detect(second));
        check(!s.finish(first, 2) && !s.finish(second, 1) && s.finish(second, 2));
        check(s.total == 2 && s.removed == 2);
        check(s.detect(second) && !s.detect(second));
        check(!s.running && "duplicate".equals(s.state));
        check(!s.finish(second, 3));

        for (String reason : new String[]{"interrupted", "expired", "untracked", "timeout"}) {
            int token = s.begin();
            check(s.detect(token));
            s.stop(reason);
            check(!s.finish(token, s.total) && !s.detect(token));
        }
        check(s.removed == 2 && s.total == 7);
        System.out.println("Session tests passed");
    }
}
