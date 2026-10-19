{
  kernel,
  lib,
  python3,
}:

assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
let
  source = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./lifecycle.c
      ./lifecycle.h
    ];
  };
in
kernel.overrideAttrs (old: {
  pname = "linux-qseecom-app-lifecycle";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postPatch = (old.postPatch or "") + ''
    python3 ${./patch.py} . ${source}
    printf '%s\n' 'CFLAGS_qcom_scm.o += -Werror' >> drivers/firmware/qcom/Makefile
  '';
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  postInstall = (old.postInstall or "") + ''
    for symbol in qcom_scm_qseecom_app_load_checked qcom_scm_qseecom_app_shutdown_checked \
      qcom_scm_qseecom_whitelist_version qcom_scm_qseecom_app_send_mod32_checked \
      qcom_scm_qseecom_listener_register_checked qcom_scm_qseecom_listener_unregister_checked; do
      grep -qE "[[:space:]]__ksymtab_$symbol$" "$out/System.map"
    done
  '';
})
