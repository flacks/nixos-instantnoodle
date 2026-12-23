set -eu
# Keep the entire production update method, including the code after
# the failed read that installs new mode records on rotation.
{
    sed '/^    \/\/ INSERT METHODS$/,$d' "$2"
    sed -n '
      /^        public boolean updateDisplayModesLocked(/,/^        }$/p
      /^        private SurfaceControl.DisplayMode getModeById(/,/^        }$/p
      /^        private DisplayModeRecord findDisplayModeRecord(/,/^        }$/p
      /^        private boolean refreshRatesEquals(/,/^        }$/p
      /^        private int findMatchingModeIdLocked(/,/^        }$/p
      /^        private int findSfDisplayModeIdLocked(/,/^        }$/p
      /^        private int getPreferredModeId(/,/^        }$/p
      /^    private static final class DisplayModeRecord {$/,/^    }$/p
    ' "$1"
    sed '1,/^    \/\/ INSERT METHODS$/d' "$2"
} >DisplayModesTest.java
javac --release 11 -Xlint:all -Werror DisplayModesTest.java
java -cp . DisplayModesTest
