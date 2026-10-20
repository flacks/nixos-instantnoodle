{ pkgs, self }:
let
  fixture = builtins.fromJSON (builtins.readFile ./userdata-gpt-policy.json);
  policies = {
    phone-one = fixture // {
      userdataGiB = 16;
    };
    phone-two = fixture // {
      userdataGiB = 32;
    };
    wrong-disk = fixture // {
      userdataGiB = 16;
      diskGuid = "22222222-2222-4222-8222-222222222222";
    };
  };
  mk = policies: self.lib.mkUserdataGptBuilders { inherit pkgs policies; };
  builders = mk policies;
  invalid = [
    null
    [ ]
    { }
    { "a'b" = policies.phone-one; }
    { phone = null; }
    { phone = builtins.removeAttrs policies.phone-one [ "primarySha256" ]; }
    {
      phone = policies.phone-one // {
        extra = "unexpected";
      };
    }
    {
      phone = policies.phone-one // {
        userdataGiB = 8;
      };
    }
    {
      phone = policies.phone-one // {
        userdataGiB = "16";
      };
    }
    {
      phone = policies.phone-one // {
        diskGuid = "not-a-uuid";
      };
    }
    {
      phone = policies.phone-one // {
        linuxGuid = "x\";raise Exception()#";
      };
    }
    {
      phone = policies.phone-one // {
        primarySha256 = "short";
      };
    }
    {
      phone = policies.phone-one // {
        backupSha256 = null;
      };
    }
    {
      phone = policies.phone-one // {
        linuxGuid = fixture.userdataGuid;
      };
    }
  ];
in
{
  storage-tools =
    assert pkgs.lib.all (policy: !(builtins.tryEval (mk policy).drvPath).success) invalid;
    pkgs.runCommand "instantnoodle-storage-tool-tests" { nativeBuildInputs = [ pkgs.python3 ]; } ''
      export ONEPLUS8_GPT_BUILDERS=${builders}
      export ONEPLUS8_ARTIFACT_TOOLS=${self.packages.x86_64-linux.oneplus8-artifact-tools}
      python3 -B ${./userdata-gpt.py}
      python3 -B ${./artifact-tools.py}
      touch "$out"
    '';
}
