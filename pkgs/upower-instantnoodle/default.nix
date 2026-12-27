{ upower }:

# Only replace the service package on the phone. Keep the stock client
# library for Phosh and other applications.
upower.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./charge-state.patch ];
})
