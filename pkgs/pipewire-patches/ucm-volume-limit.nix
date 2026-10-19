{ pipewire, python3 }:

pipewire.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./ucm-volume-limit.patch ];
  nativeCheckInputs = (old.nativeCheckInputs or [ ]) ++ [ python3 ];
  postCheck = (old.postCheck or "") + ''
    ${python3}/bin/python3 -B ${./check-ucm-volume-limit.py} ..
  '';
})
