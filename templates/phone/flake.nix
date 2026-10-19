{
  description = "My OnePlus 8";
  inputs.instantnoodle.url = "git+https://git.4ray.co/jean/nixos-instantnoodle.git";
  outputs = { instantnoodle, ... }: {
    nixosConfigurations.phone =
      (instantnoodle.lib.mkBase {
        hostName = "phone";
        modules = [ (import ./owner.nix { inherit instantnoodle; }) ];
      }).eval;
  };
}
