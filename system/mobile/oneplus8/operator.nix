{ lib, ... }: {
  options.mobile.oneplus8 = {
    firmware = lib.genAttrs [ "modem" "runtime" "sensors" ] (
      name:
      lib.mkOption {
        type = lib.types.package;
        description = "Owner-supplied ${name} firmware package; proprietary firmware is not distributed here.";
      }
    );
    operator = {
      user = lib.mkOption {
        type = lib.types.str;
        default = "mobile";
        description = "Primary Phosh user.";
      };
      description = lib.mkOption {
        type = lib.types.str;
        default = "Phone user";
      };
      initialPassword = lib.mkOption {
        type = lib.types.nullOr lib.types.str;
        default = null;
        description = "Optional initial login password. Prefer provisioning a hashed password privately.";
      };
      authorizedKeys = lib.mkOption {
        type = lib.types.listOf lib.types.str;
        default = [ ];
      };
      wheelNeedsPassword = lib.mkOption {
        type = lib.types.bool;
        default = true;
      };
    };
  };
}
