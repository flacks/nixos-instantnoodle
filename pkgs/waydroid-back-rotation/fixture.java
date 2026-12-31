// Host substitutes for Android services around the pinned System UI callbacks.
import java.util.TreeMap;

class BackRotation {
    @interface NonNull {}
    static final String DEBUG_MISSING_GESTURE_TAG = "";
    static final boolean DEBUG_MISSING_GESTURE = false;
    static class Log {
        static void i(String tag, String message) {}
        static void d(String tag, String message) {}
    }
    static class Point {
        int x, y;
        void set(int x, int y) { this.x = x; this.y = y; }
    }
    record Rect(int width, int height) {}
    static class Configuration {
        final Configuration windowConfiguration = this;
        Rect bounds;
        Configuration(int w, int h) { bounds = new Rect(w, h); }
        void updateFrom(Configuration c) { bounds = c.bounds; }
        Rect getMaxBounds() { return bounds; }
    }
    static class Region {
        boolean blocked;
        boolean contains(int x, int y) { return blocked; }
    }
    static class SysUiStatsLog {
        static final int BACK_GESTURE__TYPE__INCOMPLETE_EXCLUDED = 1;
    }

    static class Plugin {
        Rect size;
        void setDisplaySize(Point point) { size = new Rect(point.x, point.y); }
    }

    static class Handler {
        int mStartingQuickstepRotation = -1;
        final Configuration mLastReportedConfig = new Configuration(0, 0);
        final Point mDisplaySize = new Point(), mEndPoint = new Point();
        int mEdgeWidthLeft = 101, mEdgeWidthRight = 101;
        int mLeftInset, mRightInset, mBottomGestureHeight = 72, mMLEnableWidth = 27;
        boolean mIsInPip, mIsNavBarShownTransiently, mInRejectedExclusion, mLogGesture;
        final Region mPipExcludedBounds = new Region(), mNavBarOverlayExcludedBounds = new Region();
        final Region mExcludeRegion = new Region(), mUnrestrictedExcludeRegion = new Region();
        boolean mUseMLModel, mMLModelIsLoading;
        TreeMap<String, Integer> mVocab;
        String mPackageName;
        float mMLResults;
        Handler mPredictionLog = this;
        void log(String msg) {}
        int updates;
        Plugin mEdgeBackPlugin = new Plugin();
        void updateBackAnimationThresholds() { updates++; }
        void updateLongSwipeWidth() {}
        void updateDisabledForQuickstep(Configuration c) {}
        void logGesture(int type) {}
        int getBackGesturePredictionsCategory(int x, int y, int app) { throw new AssertionError(); }
        boolean accepts(int x, int y) {
            return isWithinInsets(x, y) && isWithinTouchRegion(x, y);
        }
        // HANDLER
    }

    final Handler edge = new Handler();
    final BackRotation mContext = this, mConfigChanges = this, mNavBarHelper = this;
    final BackRotation mTaskbarDelegate = this;
    final Bars mNavigationBars = new Bars();
    int creates;
    boolean recreate, taskbar;
    Object getResources() { return this; }
    int getDisplayId() { return 0; }
    Handler getEdgeBackGestureHandler() { return edge; }
    boolean shouldShowTaskbar() { return false; }
    boolean updateNavbarForTaskbar() { throw new AssertionError(); }
    boolean isInitialized() { return taskbar; }
    boolean applyNewConfig(Object resources) { return recreate; }
    void onConfigurationChanged(Configuration c) { edge.onConfigurationChanged(c); }
    static class Bars extends TreeMap<Integer, BackRotation> {
        boolean contains(int id) { return containsKey(id); }
        int keyAt(int i) { return (int) keySet().toArray()[i]; }
        BackRotation valueAt(int i) { return get(keyAt(i)); }
    }
    void recreateNavigationBar(int id) {
        // A bar created with the final configuration gets no later view callback.
        assert mNavigationBars.containsKey(id);
        if (id == getDisplayId()) {
            edge.mEdgeBackPlugin = new Plugin();
            edge.updateDisplaySize();
        }
        creates++;
    }
    // CONTROLLER

    void change(int w, int h, boolean rebuild) {
        recreate = rebuild;
        onConfigChanged(new Configuration(w, h));
    }
    public static void main(String[] args) {
        boolean fixed = args[0].equals("fixed");
        BackRotation c = new BackRotation();
        Handler back = c.edge;
        c.mNavigationBars.put(0, c);
        c.change(2400, 962, false);
        assert back.updates == 1;
        assert back.accepts(2399, 481);
        c.change(1080, 2282, true);
        c.change(1080, 1666, true);
        c.change(1080, 2306, true);
        assert c.creates == 3;
        // One initial update, one per plugin attachment, and the fixed
        // controller forwards each of the three configurations exactly once.
        assert back.updates == (fixed ? 7 : 4);
        assert back.mEdgeBackPlugin.size.equals(fixed
                ? new Rect(1080, 2306) : new Rect(2400, 962));
        if (!fixed) {
            assert back.mDisplaySize.x == 2400 && back.mDisplaySize.y == 962;
            assert !back.accepts(15, 1153) && !back.accepts(1065, 500);
            assert back.accepts(15, 500);
            System.out.println("Reproduced stale landscape bounds after portrait recreation");
            return;
        }
        assert back.mDisplaySize.x == 1080 && back.mDisplaySize.y == 2306;
        assert back.accepts(15, 1153) && back.accepts(1065, 1153);
        assert !back.accepts(540, 1153) && !back.accepts(15, 2234);
        back.mExcludeRegion.blocked = true;
        assert !back.accepts(15, 1153);
        back.mExcludeRegion.blocked = false;
        c.change(1080, 1666, true);
        assert !back.accepts(15, 1600);
        c.change(2400, 962, true);
        assert back.accepts(2380, 480) && !back.accepts(1065, 480);
        c.mNavigationBars.put(2, c);
        int previous = back.updates;
        c.change(1080, 2306, true);
        assert back.updates == previous + 2;
        assert back.mEdgeBackPlugin.size.equals(new Rect(1080, 2306));
        previous = back.updates;
        c.mNavigationBars.remove(0);
        c.change(1080, 2306, true);
        assert back.updates == previous;
        c.mNavigationBars.clear();
        c.change(1080, 2306, true);
        assert back.updates == previous;
        System.out.println("PASS Back bounds after navigation bar recreation");
    }
}
