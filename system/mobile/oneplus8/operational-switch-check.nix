{
  lib,
  parameters ? "/sys/module/mhi_pci_generic/parameters",
}:
''
  if [ "$2" != boot ]; then
    for parameter in operational_recovery operational_pmic_reset; do
      if ! IFS= read -r value < ${lib.escapeShellArg parameters}/"$parameter" || [ "$value" != Y ]; then
        echo "Operational modem recovery requires a matching boot mode; select this configuration with 'boot', then reboot." >&2
        exit 1
      fi
    done
  fi
''
