{ libqmi }:

libqmi.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [
    ./loc-client-identification-upstream.patch
    ./loc-engine-lock-clients.patch
    ./voice-alerting-type.patch
    ./voice-manage-ip.patch
  ];
})
