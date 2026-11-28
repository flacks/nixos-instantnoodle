{ libssc }:

libssc.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [
    ./discovery-lifetime.patch
    ./wise-light-fallback.patch
    ./sync-lifecycle.patch
  ];
})
