_final: prev:

# The OnePlus 8 kernel is deliberately built without module signing
# (`# CONFIG_MODULE_SIG is not set`), so kbuild emits neither a per-module
# `.cer` nor a concatenated `modules.cer`. nixpkgs' kernel module assembly
# assumes upstream signing and unconditionally concatenates those
# certificates, which fails with "cannot stat ... modules.cer".
#
# Skip only that concatenation, and only for this kernel. Signing itself stays
# off: the device unlocks through keymaster and uses file-based encryption, so
# changing the kernel's signing configuration would risk boot.
let
  kernel = prev.linux_oneplus8_voice or null;
  dropCertificateMerge = text:
    let
      lines = builtins.split "\n" text;
      start = "        # Replace the individual kmodigest";
      matches = line: builtins.isString line &&
        (builtins.match ".*modules\\.cer.*|.*Replace the individual kmodigest.*" line != null);
    in
    # Keep every line except the certificate concatenation block.
    builtins.concatStringsSep "\n" (builtins.filter (l: builtins.isString l && !(matches l)) lines);
in
if kernel == null then { } else {
  # Only the 7.1.9 voice kernel is used by this device; never touch 6.18.
  linux_oneplus8_voice = kernel.overrideAttrs (old: {
    postInstall = dropCertificateMerge (old.postInstall or "");
  });
}
