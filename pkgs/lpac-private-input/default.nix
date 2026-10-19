{
  lib,
  lpac,
  libqrtr-glib,
  enableQrtr ? false,
}:

lpac.overrideAttrs (old: {
  pname = "lpac-private-input" + lib.optionalString enableQrtr "-qrtr";
  patches = (old.patches or [ ]) ++ [ ./activation-code-stdin.patch ];
  cmakeFlags =
    (old.cmakeFlags or [ ]) ++ lib.optional enableQrtr (lib.cmakeBool "LPAC_WITH_APDU_QMI_QRTR" true);
  buildInputs = (old.buildInputs or [ ]) ++ lib.optional enableQrtr libqrtr-glib;
})
