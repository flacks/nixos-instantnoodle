{
  kernel,
  lib,
  python3,
}:

# Isolated object build. Never substitute for the phone kernel.
assert kernel.system == "aarch64-linux";
assert kernel.modDirVersion == "7.3.7";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-nfc-release-objects";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
  postConfigure = ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    for option in COMMON_CLK QCOM_COMMAND_DB QCOM_RPMH QCOM_CLK_RPMH OF PM_SLEEP \
        REGULATOR REGULATOR_QCOM_RPMH SPMI SPMI_MSM_PMIC_ARB REGMAP_SPMI MFD_SPMI_PMIC \
        PM SUSPEND PM_GENERIC_DOMAINS ARM_PSCI_CPUIDLE_DOMAIN USB_DWC3_QCOM MODULES MODULE_UNLOAD; do
      grep -Fxq "CONFIG_$option=y" "$buildRoot/.config"
    done
    grep -Fxq 'CONFIG_PHY_QCOM_USB_SNPS_FEMTO_V2=m' "$buildRoot/.config"
    for option in OF_OVERLAY MODULE_FORCE_UNLOAD; do
      grep -Fxq "# CONFIG_$option is not set" "$buildRoot/.config"
    done
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    srcRoot="$(realpath "$buildRoot/..")"
    test -s "$srcRoot/drivers/clk/qcom/clk-rpmh.c"
    python3 -B ${./.}/test_transport.py "$srcRoot"
    python3 -B ${./.}/test_handoff.py "$srcRoot"
    for check in test_pmic test_board test_lifetime test_trigger; do
      cc -pthread -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -UNDEBUG \
        ${./.}/"$check.c" -o "$check"
      ./"$check"
    done
    for change in ${./transport.patch} ${./provider.patch}; do
      patch --batch --forward --fuzz=0 -d "$srcRoot" -p1 < "$change"
    done
    cp ${./board.h} "$srcRoot/drivers/clk/qcom/board.h"
    cp ${./lifetime.h} "$srcRoot/drivers/clk/qcom/lifetime.h"
    cp ${./trigger.h} "$srcRoot/drivers/clk/qcom/trigger.h"
    cp ${./owner.h} "$srcRoot/drivers/clk/qcom/owner.h"
    cp ${./pmic.h} "$srcRoot/drivers/clk/qcom/pmic.h"
    # Separate compile-only handoff. Never link it to the BB3 experiment.
    cp ${./handoff.h} "$srcRoot/drivers/regulator/op8-handoff.h"
    echo '#include "op8-handoff.h"' >> "$srcRoot/drivers/regulator/core.c"
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" KCFLAGS=-Werror \
      drivers/regulator/core.o drivers/clk/qcom/clk-rpmh.o drivers/soc/qcom/rpmh.o drivers/soc/qcom/rpmh-rsc.o
    cmp "$buildRoot/.config" ${kernel}/build.config
    cd "$buildRoot"
    ld -r -o release.o drivers/clk/qcom/clk-rpmh.o drivers/soc/qcom/{rpmh,rpmh-rsc}.o
    cp drivers/regulator/core.o handoff.o
    nm handoff.o > handoff-symbols
    grep -E ' t op8_handoff_step$' handoff-symbols
    if grep -E ' [A-Z] op8_|__ksymtab_op8_' handoff-symbols; then
      exit 1
    fi
    nm release.o > symbols
    for localfn in op8_run_once op8_submit op8_status op8_pulse_worker op8_control_init; do
      grep -E " t $localfn$" symbols
    done
    grep -E ' T rpmh_try_write_active$' symbols
    for ref in wait_for_completion_timeout regulator_disable regmap_read try_module_get \
        pm_runtime_get_if_active __pm_runtime_resume register_pm_notifier unregister_pm_notifier system_transition_mutex \
        system_dfl_long_wq queue_work_on clk_is_match of_regulator_get_optional; do
      grep -E " U $ref$" symbols
    done
    if grep -E ' U (rpmh_(cache_active|try_write_active|rsc_send_data)|i2c_|gpiod_)|__ksymtab_rpmh_try_write_active' symbols; then
      exit 1
    fi
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    cd "$buildRoot"
    mkdir -p "$out"
    cp release.o symbols handoff.o handoff-symbols "$out/"
    cp .config "$out/build.config"
    printf '%s\n' '${kernel}' > "$out/baseline-kernel"
    (cd "$out"; sha256sum baseline-kernel build.config release.o symbols handoff.o handoff-symbols > SHA256SUMS)
  '';
  dontPatchELF = true;
  dontStrip = true;
  meta = (old.meta or { }) // {
    description = "Offline OnePlus 8 NFC clock release experiment for an exact kernel";
    license = lib.licenses.gpl2Only;
  };
})
