import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

// Supply only the boundaries used by the extracted LocalDisplayDevice code.
class DisplayModesTest {
    static final class SurfaceControl {
        static final class DisplayMode {
            int id, width, height, group;
            float refreshRate = 60;
            DisplayMode(int id, int width, int height) {
                this.id = id;
                this.width = width;
                this.height = height;
            }
        }

        static final class DesiredDisplayModeSpecs {
            int defaultMode;
            float primaryRefreshRateMin, primaryRefreshRateMax;
            float appRequestRefreshRateMin, appRequestRefreshRateMax;
        }
    }

    static final class Display {
        static final class Mode {
            int id, width, height;
            float rate;
            float[] alternatives;
            int getModeId() { return id; }
            int getPhysicalWidth() { return width; }
            int getPhysicalHeight() { return height; }
            float getRefreshRate() { return rate; }
            float[] getAlternativeRefreshRates() { return alternatives; }
        }
    }

    private static int nextId = 100;
    static Display.Mode createMode(int w, int h, float rate, float[] alternatives) {
        Display.Mode m = new Display.Mode();
        m.id = nextId++;
        m.width = w;
        m.height = h;
        m.rate = rate;
        m.alternatives = alternatives;
        return m;
    }

    private static final class Modes {
        final ArrayList<DisplayModeRecord> records = new ArrayList<>();
        int size() { return records.size(); }
        void clear() { records.clear(); }
        void put(int id, DisplayModeRecord r) {
            if (id != r.mMode.getModeId() || get(id) != null) throw new AssertionError();
            records.add(r);
        }
        DisplayModeRecord valueAt(int i) { return records.get(i); }
        int indexOfKey(int id) {
            for (int i = 0; i < size(); i++) {
                if (valueAt(i).mMode.getModeId() == id) return i;
            }
            return -1;
        }
        DisplayModeRecord get(int id) {
            int i = indexOfKey(id);
            return i < 0 ? null : valueAt(i);
        }
    }

    static final class Slog {
        static void d(String tag, String msg) {}
        static void w(String tag, String msg) {}
        static void e(String tag, String msg) {}
    }

    private static final String TAG = "fixture";
    private static final int INVALID_MODE_ID = -1;
    private static final class Range { float min, max; }
    private static final class Specs {
        int baseModeId = INVALID_MODE_ID;
        final Range primaryRefreshRateRange = new Range();
        final Range appRequestRefreshRateRange = new Range();
    }

    private final Modes mSupportedModes = new Modes();
    private final Specs mDisplayModeSpecs = new Specs();
    private boolean mDisplayModeSpecsInvalid, mIsBootDisplayModeSupported;
    private int mActiveModeId = INVALID_MODE_ID, mUserPreferredModeId = INVALID_MODE_ID;
    private int mSystemPreferredModeId = INVALID_MODE_ID;
    private int mDefaultModeId = INVALID_MODE_ID, mDefaultModeGroup, traversals;
    private Display.Mode mUserPreferredMode;
    private SurfaceControl.DisplayMode mActiveSfDisplayMode;
    private SurfaceControl.DisplayMode[] mSfDisplayModes;
    private void sendTraversalRequestLocked() { traversals++; }
    private int findUserPreferredModeIdLocked(Display.Mode mode) { throw new AssertionError(); }

    // INSERT METHODS

    private void check(boolean value, String reason) {
        if (!value) throw new AssertionError(reason);
    }

    private boolean update(SurfaceControl.DisplayMode mode,
                           SurfaceControl.DesiredDisplayModeSpecs specs) {
        // Model a completed prior traversal, then one new hotplug notification.
        mDisplayModeSpecsInvalid = false;
        traversals = 0;
        return updateDisplayModesLocked(new SurfaceControl.DisplayMode[]{mode},
                INVALID_MODE_ID, mode.id, specs);
    }

    private void run() {
        SurfaceControl.DisplayMode portrait = new SurfaceControl.DisplayMode(0, 1080, 2400);
        SurfaceControl.DisplayMode landscape = new SurfaceControl.DisplayMode(8, 2400, 1080);
        SurfaceControl.DesiredDisplayModeSpecs specs = new SurfaceControl.DesiredDisplayModeSpecs();
        specs.defaultMode = portrait.id;
        check(update(portrait, null), "first connection must establish a base mode");
        int original = mActiveModeId;
        check(original != INVALID_MODE_ID && original == mDisplayModeSpecs.baseModeId, "base");
        check(!update(portrait, specs) && traversals == 0, "matching settings");
        check(!update(portrait, null), "unchanged geometry");
        check(mDisplayModeSpecsInvalid && traversals == 1, "request policy reapplication");
        check(mActiveModeId == original, "preserve mode");
        check(!update(portrait, specs) && !mDisplayModeSpecsInvalid && traversals == 0,
                "matching settings after recovery");
        specs.primaryRefreshRateMax = 90;
        check(!update(portrait, specs) && mDisplayModeSpecsInvalid && traversals == 1,
                "still notice refresh range changes");
        specs.primaryRefreshRateMax = 0;
        check(update(landscape, null), "apply rotation despite missing settings");
        check(mDisplayModeSpecsInvalid && traversals > 0 && mActiveModeId != original,
                "new active mode");
        check(mSupportedModes.size() == 1 && mDisplayModeSpecs.baseModeId == mActiveModeId
                && mSupportedModes.get(mActiveModeId).mMode.getPhysicalWidth() == 2400,
                "publish new geometry");
        specs.defaultMode = landscape.id;
        check(!update(landscape, specs) && !mDisplayModeSpecsInvalid && traversals == 0,
                "no repeated request after recovery");
        check(update(portrait, null), "return to portrait");
        System.out.println("PASS missing mode settings, reapply, rotation, recovery, range change");
    }

    public static void main(String[] args) { new DisplayModesTest().run(); }
}
