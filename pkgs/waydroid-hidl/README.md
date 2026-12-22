# Waydroid Android 13 service manager experiment

This standalone package builds the ARM64 platform `libhidlbase.so` and a
separate, silent decoder probe. No phone profile installs either output.

Waydroid refreshes a shared smart pointer on each hardware service manager
lookup so callers can select Android or host Binder. The original function
releases the lock before acquiring the caller's strong reference. A second
lookup can clear or replace the result in that interval. Returning from
inside the lock lets C++ copy the reference before the lock guard exits.
The access check, wait for the Android service manager, host selection and
per-call refresh stay intact.

## Build and checks

From the root of this repository, set `OPERATOR` to a checkout of the
operator NixOS flake. The comparison used its Nixpkgs revision
`0bb8272318b4ca41bf0edc6224df3e3e3046b70d`. A native ARM builder is
required. With remote builders configured in Nix, run

```sh
export OPERATOR="$HOME/Sources/nixos"
nix build --impure --expr '
  let
    source = "git+file://" + builtins.getEnv "OPERATOR";
    flake = builtins.getFlake (source + "?rev=41f295d4128331fb4495a3b6f6b3aaa6e51ab669");
    pkgs = import flake.inputs.nixpkgs { system = "aarch64-linux"; };
    pkg = pkgs.callPackage ./pkgs/waydroid-hidl {};
  in [ pkg pkg.probe ]
' --max-jobs 0 --builders @/etc/nix/machines --no-link --print-out-paths
```

The build uses the Android 13 Waydroid patches, including the generator
changes, and the September 27, 2026 VANILLA system image pinned by the
display package. It checks the original library digest before linking.

* `test-lookup.py` compiles the extracted lookup function with simulated
  Binder endpoints. A second lookup runs at unlock, before the first
  Android caller continues. Before the patch the first caller receives
  the second proxy, even when both callers use the same Android endpoint.
  The test covers both endpoint combinations, access denial and retry.
* `check-abi.py` compares the platform library's strong exports, exported
  object sizes, SONAME and dependencies. It checks both outputs for ARM64
  and embedded search paths, and verifies the probe's Android interpreter.

These checks do not establish full binary compatibility. In the tested
build all 1,195 strong exports matched. Four weak C++ exports disappeared,
four others appeared and the rebuild imported `__register_atfork@LIBC`.
The 32-bit and VNDK copies are outside the scope of the experiment.

## Process-only comparison

Use a private temporary directory belonging to Android's shell user
(UID 2000). Copy only `probe/bin/decoder` as `decoder` and
`out/lib64/libhidlbase.so` as `libhidlbase.so` into it. Verify the copies
against the build, run the following there, then remove both files and
the temporary directory even if either test fails.

```sh
timeout -k 1 7 env -u LD_LIBRARY_PATH ./decoder
timeout -k 1 7 env LD_LIBRARY_PATH="$PWD" ./decoder
```

Require a successful exit, `decoded_and_released=12,12` and a single
reported mapping per process. The first must be `/system/lib64/libhidlbase.so`
and the second the temporary file. Reject the comparison if the paths
disagree. Keep the loader setting local to the second process.

Each worker creates the software AAC decoder twelve times. Each round
queues four generated silent access units and end of stream, counts 8,192
output bytes and releases the codec. No playback, recording, media files
or user input are involved. Success checks basic decoder compatibility.
It cannot establish whether Android's original framework crash is fixed.
A separate crash during codec shutdown in `LWOmx::~LWOmx` remains
unexplained. Keep that failure distinct from manager lookup during setup.
