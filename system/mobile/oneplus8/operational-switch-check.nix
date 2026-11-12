{
  lib,
  operational ? true,
  parameters ? "/sys/module/mhi_pci_generic/parameters",
  cmdline ? "/proc/cmdline",
}:
let
  refuse = ''
    echo "A modem ownership change requires a matching boot mode; select this configuration with 'boot', then reboot." >&2
    exit 1
  '';
in
''
  if [ "$2" != boot ]; then
    ${
      if operational then
        ''
          for parameter in operational_recovery operational_pmic_reset; do
            if ! IFS= read -r value < ${lib.escapeShellArg parameters}/"$parameter" || [ "$value" != Y ]; then
              ${refuse}
            fi
          done
        ''
      else
        ''
          if [ -e ${lib.escapeShellArg parameters}/operational_recovery ]; then
            if ! IFS= read -r value < ${lib.escapeShellArg parameters}/operational_recovery || [ "$value" != N ]; then
              ${refuse}
            fi
          else
            # Older legacy kernels expose neither the mode nor a request for it.
            # A missing driver on an operational boot cannot impersonate legacy.
            if ! IFS= read -r boot_options < ${lib.escapeShellArg cmdline}; then
              ${refuse}
            fi
            for option in $boot_options; do
              case "$option" in
                mhi_pci_generic.operational_recovery|mhi_pci_generic.operational_recovery=*)
                  ${refuse}
                  ;;
              esac
            done
          fi
        ''
    }
  fi
''
