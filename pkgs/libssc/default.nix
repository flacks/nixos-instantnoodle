{ libssc }:

libssc.overrideAttrs (old: {
  # Discovery lifetime and the wise-light fallback are upstream in 0.4.4.
  patches = (old.patches or [ ]) ++ [
    ./sync-lifecycle.patch
  ];
})
